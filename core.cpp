#include "core.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>

#include <SDL2/SDL.h>
#include <SDL2/SDL_mixer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>

namespace {

constexpr int kLanes = 7;
constexpr int kSteps = 16;
constexpr int kSampleRate = 44100;
constexpr int kChannels = 64;
constexpr double kDefaultSkipAmount = 0.6;
constexpr double kDefaultSilenceAmount = 0.005;
constexpr double kDefaultSamplesAmount = 0.01;
const char laneChars[kLanes] = {'k', 's', 'h', 'c', 't', 'r', 'o'};

bool fuzzyEq(double a, double b) { return std::abs(a - b) < 1e-9; }

QStringList patternsToList(const QVector<QString> &patterns)
{
    QStringList list;
    list.reserve(patterns.size());
    for (const auto &p : patterns) list.append(p);
    return list;
}

// Keep only the lane's own char (lower = hit, upper = accented) and spaces.
QString sanitizePattern(const QString &pattern, int lane)
{
    QString out = pattern.leftJustified(kSteps, QChar(' ')).left(kSteps);
    const QChar lower = QChar::fromLatin1(laneChars[lane]);
    const QChar upper = lower.toUpper();
    for (int i = 0; i < out.size(); ++i) {
        if (out[i] != QChar(' ') && out[i] != lower && out[i] != upper)
            out[i] = QChar(' ');
    }
    return out;
}

bool validPatterns(const QStringList &patterns)
{
    if (patterns.size() != kLanes) return false;
    for (const auto &p : patterns) {
        if (p.size() != kSteps) return false;
    }
    return true;
}

// --- synthesized sounds -------------------------------------------------
// Every buffer is stereo interleaved int16 matching Mix_OpenAudio's format,
// with a short fade at both ends so nothing clicks.

struct StereoBuffer {
    std::unique_ptr<int16_t[]> data;
    int frames = 0;
};

int16_t clampSample(double v)
{
    v = std::clamp(v, -1.0, 1.0);
    return static_cast<int16_t>(std::lround(v * 30000.0));
}

void applyFades(int16_t *data, int frames, int channels, int fadeFrames)
{
    const int n = std::min(fadeFrames, frames / 2);
    for (int i = 0; i < n; ++i) {
        const double g = static_cast<double>(i) / static_cast<double>(n);
        for (int c = 0; c < channels; ++c) {
            data[i * channels + c] = static_cast<int16_t>(data[i * channels + c] * g);
            const int j = frames - 1 - i;
            data[j * channels + c] = static_cast<int16_t>(data[j * channels + c] * g);
        }
    }
}

struct Noise {
    std::mt19937 rng;
    std::uniform_real_distribution<double> dist{-1.0, 1.0};
    double lp = 0.0;
    double white() { return dist(rng); }
    // One-pole high-pass: bright, hissy noise for hats and cymbals.
    double high(double alpha)
    {
        const double x = white();
        lp += alpha * (x - lp);
        return x - lp;
    }
};

StereoBuffer kickBuffer(int rate, double seconds = 0.28)
{
    const int frames = static_cast<int>(rate * seconds);
    StereoBuffer buf{std::make_unique<int16_t[]>(static_cast<size_t>(frames) * 2), frames};
    Noise noise{std::mt19937{12345}};
    double phase = 0.0;
    for (int i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / rate;
        const double freq = 42.0 + 100.0 * std::exp(-t * 9.0);
        phase += 2.0 * M_PI * freq / rate;
        const double env = std::exp(-t * 10.0);
        const double click = 0.25 * std::exp(-t * 70.0) * noise.white();
        const double s = clampSample(std::sin(phase) * env + click) / 32767.0;
        buf.data[static_cast<size_t>(i) * 2] = clampSample(s);
        buf.data[static_cast<size_t>(i) * 2 + 1] = clampSample(s);
    }
    applyFades(buf.data.get(), frames, 2, rate / 200);
    return buf;
}

StereoBuffer sawBuffer(double freq, int rate, int durationMs)
{
    const int frames = rate * durationMs / 1000;
    StereoBuffer buf{std::make_unique<int16_t[]>(static_cast<size_t>(frames) * 2), frames};
    const double rc = 1.0 / (500.0 * 2 * M_PI);
    const double dt = 1.0 / rate;
    const double alpha = dt / (rc + dt);
    double prev = 0.0;
    for (int i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / rate;
        const double period = static_cast<double>(rate) / freq;
        double s = 2.0 * (std::fmod(static_cast<double>(i), period) / period - 0.5);
        s = alpha * s + (1.0 - alpha) * prev;
        prev = s;
        s *= std::exp(-t * 4.0);
        buf.data[static_cast<size_t>(i) * 2] = clampSample(s);
        buf.data[static_cast<size_t>(i) * 2 + 1] = clampSample(s);
    }
    applyFades(buf.data.get(), frames, 2, rate / 200);
    return buf;
}

StereoBuffer synthBufferForLane(int lane, int rate)
{
    Noise noise{std::mt19937{static_cast<unsigned>(1000 + lane * 7919)}};
    switch (lane) {
    case 0:
        return kickBuffer(rate);
    case 1: { // snare: bright noise burst over a 185 Hz body
        const int frames = static_cast<int>(rate * 0.22);
        StereoBuffer buf{std::make_unique<int16_t[]>(static_cast<size_t>(frames) * 2), frames};
        Noise noiseR{std::mt19937{4242}};
        double phase = 0.0;
        for (int i = 0; i < frames; ++i) {
            const double t = static_cast<double>(i) / rate;
            phase += 2.0 * M_PI * 185.0 / rate;
            const double body = std::sin(phase) * std::exp(-t * 22.0) * 0.5;
            const double burst = std::exp(-t * 14.0);
            buf.data[static_cast<size_t>(i) * 2] = clampSample(body + noise.high(0.35) * burst * 0.85);
            buf.data[static_cast<size_t>(i) * 2 + 1] = clampSample(body + noiseR.high(0.35) * burst * 0.85);
        }
        applyFades(buf.data.get(), frames, 2, rate / 200);
        return buf;
    }
    case 2: // closed hat
    case 6: { // open hat: same recipe, longer tail
        const double seconds = lane == 2 ? 0.06 : 0.4;
        const double decay = lane == 2 ? 80.0 : 10.0;
        const int frames = static_cast<int>(rate * seconds);
        StereoBuffer buf{std::make_unique<int16_t[]>(static_cast<size_t>(frames) * 2), frames};
        Noise noiseR{std::mt19937{777}};
        for (int i = 0; i < frames; ++i) {
            const double t = static_cast<double>(i) / rate;
            const double env = std::exp(-t * decay) * 0.8;
            buf.data[static_cast<size_t>(i) * 2] = clampSample(noise.high(0.4) * env);
            buf.data[static_cast<size_t>(i) * 2 + 1] = clampSample(noiseR.high(0.4) * env);
        }
        applyFades(buf.data.get(), frames, 2, rate / 200);
        return buf;
    }
    case 3: { // crash: long bright wash
        const int frames = static_cast<int>(rate * 1.2);
        StereoBuffer buf{std::make_unique<int16_t[]>(static_cast<size_t>(frames) * 2), frames};
        Noise noiseR{std::mt19937{31337}};
        for (int i = 0; i < frames; ++i) {
            const double t = static_cast<double>(i) / rate;
            const double env = std::exp(-t * 3.0);
            buf.data[static_cast<size_t>(i) * 2] = clampSample(noise.high(0.25) * env * 0.85);
            buf.data[static_cast<size_t>(i) * 2 + 1] = clampSample(noiseR.high(0.25) * env * 0.85);
        }
        applyFades(buf.data.get(), frames, 2, rate / 200);
        return buf;
    }
    case 4: { // tom: pitched sine with a downward sweep
        const int frames = static_cast<int>(rate * 0.35);
        StereoBuffer buf{std::make_unique<int16_t[]>(static_cast<size_t>(frames) * 2), frames};
        double phase = 0.0;
        for (int i = 0; i < frames; ++i) {
            const double t = static_cast<double>(i) / rate;
            const double freq = 55.0 + 65.0 * std::exp(-t * 3.0);
            phase += 2.0 * M_PI * freq / rate;
            const double s = std::sin(phase) * std::exp(-t * 7.0);
            buf.data[static_cast<size_t>(i) * 2] = clampSample(s);
            buf.data[static_cast<size_t>(i) * 2 + 1] = clampSample(s);
        }
        applyFades(buf.data.get(), frames, 2, rate / 200);
        return buf;
    }
    case 5: { // ride: metallic partials plus a noise ping
        const int frames = static_cast<int>(rate * 0.9);
        StereoBuffer buf{std::make_unique<int16_t[]>(static_cast<size_t>(frames) * 2), frames};
        static const double partials[] = {420.0, 563.0, 845.0, 1180.0};
        for (int i = 0; i < frames; ++i) {
            const double t = static_cast<double>(i) / rate;
            double s = noise.high(0.3) * std::exp(-t * 6.0) * 0.35;
            for (double f : partials)
                s += std::sin(2.0 * M_PI * f * t) * std::exp(-t * 3.5) * 0.16;
            const double v = clampSample(s) ;
            buf.data[static_cast<size_t>(i) * 2] = v;
            buf.data[static_cast<size_t>(i) * 2 + 1] = v;
        }
        applyFades(buf.data.get(), frames, 2, rate / 200);
        return buf;
    }
    default:
        return kickBuffer(rate);
    }
}

const std::vector<double> bassFrequencies = {
    16.35, 17.32, 18.35, 19.45, 20.60, 21.83, 23.12, 24.50,
    25.96, 27.50, 29.14, 30.87
};

// The MusicRadar defaults the original player picked, kept so a fresh
// install starts with the same kit it always did.
int defaultLaneForBasename(const QString &baseLower)
{
    if (baseLower.contains(QStringLiteral("cycdh_eleck01-kick02"))) return 0;
    if (baseLower.contains(QStringLiteral("acoustic snare-02"))) return 1;
    if (baseLower.contains(QStringLiteral("cycdh_sab_clhat-10"))) return 2;
    if (baseLower.contains(QStringLiteral("cycdh_trashe-01"))) return 3;
    if (baseLower.contains(QStringLiteral("cycdh_k3tom-01"))) return 4;
    if (baseLower.contains(QStringLiteral("cycdh_eleck01-cymbal"))) return 5;
    if (baseLower.contains(QStringLiteral("cycdh_k3ophat-01"))) return 6;
    return -1;
}

// Built-in styles: one bar (16 steps) of pattern per lane, plus the tempo
// (musical bpm), swing and randomness amounts that make the pattern land.
// Deliberately no samples/volumes here — a style is a groove, not a kit, so
// loading one never disturbs the user's sample or volume selection. Amounts
// are set low (not zero) so the machine's random character stays, without
// shifting the backbeat the style is recognised by. Patterns are anchored
// the usual way: snare on beats 2 & 4, except the halftime trap pattern.
struct BuiltinStyle {
    const char *name;
    double musicalBpm;
    double swing;
    double skipAmount;
    double silenceAmount;
    double samplesAmount;
    const char *patterns[kLanes]; // kick, snare, hat, crash, tom, ride, ophat
};

const BuiltinStyle kBuiltinStyles[] = {
    {"Hip Hop - Boom Bap", 90.0, 0.18, 0.10, 0.005, 0.01,
     {"k      k  k     ",
      "    S       S   ",
      "H hhH h H hhH   ",
      "                ",
      "                ",
      "                ",
      "              o "}},
    {"Hip Hop - Laid Back", 82.0, 0.28, 0.10, 0.005, 0.01,
     {"k          k    ",
      "    S       S   ",
      "H hhh h H hhh   ",
      "                ",
      "              tt",
      "                ",
      "                "}},
    {"Hip Hop - Trap Bounce", 140.0, 0.05, 0.05, 0.005, 0.01,
     {"k  k      k     ",
      "        S       ",
      "HhhhHhhhHhhhHh h",
      "                ",
      "                ",
      "                ",
      "              o "}},
    {"DnB - Two-Step", 174.0, 0.0, 0.05, 0.005, 0.01,
     {"k         k     ",
      "    S       S   ",
      "h H h H h H h   ",
      "                ",
      "                ",
      "                ",
      "              o "}},
    {"DnB - Liquid", 172.0, 0.04, 0.05, 0.005, 0.01,
     {"k         k     ",
      "    S       S   ",
      "H   H   H   H   ",
      "                ",
      "                ",
      "  r   r   r   r ",
      "                "}},
    {"DnB - Rolling", 178.0, 0.0, 0.05, 0.005, 0.01,
     {"k       k k     ",
      "    S  s    S  s",
      "HhhhHhhhHhhhHh h",
      "                ",
      "                ",
      "                ",
      "              o "}},
};

} // namespace

namespace autodrums {

bool isPlayableSampleFile(const QString &path)
{
    const QFileInfo info(path);
    const QString ext = info.suffix().toLower();
    if (ext != QStringLiteral("wav") && ext != QStringLiteral("ogg") &&
        ext != QStringLiteral("flac") && ext != QStringLiteral("mp3"))
        return false;
    const QString base = info.baseName().toLower();
    return !base.contains(QStringLiteral("loop")) && !base.contains(QStringLiteral("bpm"));
}

int laneForSamplePath(const QString &path)
{
    const QFileInfo info(path);
    const QString base = info.baseName().toLower();
    const auto has = [&base](const char *needle) {
        return base.contains(QString::fromLatin1(needle));
    };

    if (const int lane = defaultLaneForBasename(base); lane >= 0) return lane;

    // Open hat before closed hat, and before the generic "hat" fallback.
    if (has("ophat") || has("openhat") || has("hlfop") || has("halfopen") ||
        has("half-open") || has("half open") || (has("open") && has("hat")))
        return 6;
    if (has("clhat") || has("closedhat") || has("clsd") || has("pdhat") ||
        has("hfhat") || has("revhat") || (has("closed") && has("hat")) ||
        (has("pdl") && has("hat")))
        return 2;
    if (has("kick")) return 0;
    if (has("snare") || has("snr") || has("sdst") || has("sidestick") ||
        has("side stick") || has("rim") || has("flam") || has("clap") || has("brsh"))
        return 1;
    if (has("crash") || has("trash") || has("china")) return 3;
    if (has("ride")) return 5;
    if (has("tom")) return 4;
    if (has("cymbal")) return 5;
    if (has("hat")) return 2;

    // User libraries are often organised by folder instead of filename
    // ("samples/Snares/…", "Hi Hats/…"). Nearest parent wins.
    const QStringList parts = info.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (int i = parts.size() - 1; i >= 0; --i) {
        const QString p = parts.at(i).toLower();
        if (p.contains(QStringLiteral("ophat")) || p.contains(QStringLiteral("open hat"))) return 6;
        if (p.contains(QStringLiteral("kick"))) return 0;
        if (p.contains(QStringLiteral("snare")) || p.contains(QStringLiteral("snr"))) return 1;
        if (p.contains(QStringLiteral("hihat")) || p.contains(QStringLiteral("hi hat")) ||
            p.contains(QStringLiteral("hats")) || p == QStringLiteral("hat")) return 2;
        if (p.contains(QStringLiteral("tom"))) return 4;
        if (p.contains(QStringLiteral("ride"))) return 5;
        if (p.contains(QStringLiteral("crash")) || p.contains(QStringLiteral("cymbal"))) return 3;
    }
    return -1;
}

} // namespace autodrums

DrumModel::DrumModel(QObject *parent)
    : QObject(parent)
{
    m_patterns = {
        QStringLiteral("k   k   Kk  k   "),
        QStringLiteral("  s           s "),
        QStringLiteral(" h h hhh  hh h h"),
        QStringLiteral("        c       "),
        QStringLiteral("t               "),
        QStringLiteral("  r             "),
        QStringLiteral("    o           ")
    };
    for (int lane = 0; lane < kLanes; ++lane)
        m_patterns[lane] = sanitizePattern(m_patterns[lane], lane);

    m_gridVar = gridToVariant();
    m_volumesVar.clear();
    for (double v : m_volumes) m_volumesVar.append(v);

    m_beatTimer.setTimerType(Qt::PreciseTimer);
    m_beatTimer.setSingleShot(true);
    connect(&m_beatTimer, &QTimer::timeout, this, &DrumModel::onBeatTimeout);

    m_configPath = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + "/autodrums";
    QDir().mkpath(m_configPath);
    m_presets = listPresets();

    loadSamples();
    loadSettings();
}

DrumModel::Generated::~Generated()
{
    if (chunk) Mix_FreeChunk(chunk);
}

DrumModel::~DrumModel()
{
    m_beatTimer.stop();
    saveSettings();
    // Stop everything that could still be reading a chunk (or its backing
    // buffer) before freeing them, and only then tear the mixer down.
    if (m_mixOpened) Mix_HaltChannel(-1);
    m_generated.clear();
    freeAllChunks();
    if (m_mixOpened) {
        Mix_CloseAudio();
        m_mixOpened = false;
    }
    if (m_sdlOpened) {
        SDL_Quit();
        m_sdlOpened = false;
    }
}

QString DrumModel::samplesDir() const
{
    const QString env = qEnvironmentVariable("AUTODRUMS_SAMPLES");
    if (!env.isEmpty() && QDir(env).exists()) return env;

    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString exeDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        appData + QStringLiteral("/samples"),
        QDir::homePath() + QStringLiteral("/.var/app/io.github.wegweg7979.autodrums/data/autodrums/samples"),
        QDir::currentPath() + QStringLiteral("/musicradar-drum-samples"),
        QDir::currentPath() + QStringLiteral("/samples"),
        exeDir + QStringLiteral("/../share/autodrums/samples"),
        exeDir + QStringLiteral("/samples"),
        exeDir + QStringLiteral("/musicradar-drum-samples")
    };
    for (const QString &candidate : candidates) {
        const QDir dir(candidate);
        if (dir.exists() && !dir.entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot).isEmpty())
            return candidate;
    }
    return candidates.first();
}

// SDL reads SDL_AUDIODRIVER when the audio subsystem initializes, so the
// override has to be in place across a subsystem restart and removed again
// afterwards; leaving it set in the environment would pin every later open
// to the dummy driver.
bool DrumModel::openAudioDevice(bool dummy)
{
    const QByteArray saved = qgetenv("SDL_AUDIODRIVER");
    if (dummy) qputenv("SDL_AUDIODRIVER", "dummy");
    else if (!saved.isEmpty()) qunsetenv("SDL_AUDIODRIVER");
    if (SDL_WasInit(SDL_INIT_AUDIO)) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    const bool inited = SDL_InitSubSystem(SDL_INIT_AUDIO) == 0;
    const bool opened = inited && Mix_OpenAudio(kSampleRate, AUDIO_S16SYS, 2, 512) >= 0;
    if (!saved.isEmpty()) qputenv("SDL_AUDIODRIVER", saved);
    else qunsetenv("SDL_AUDIODRIVER");
    m_sdlOpened = true;
    return opened;
}

bool DrumModel::ensureAudio()
{
    const auto startUsing = [this]() {
        m_mixOpened = true;
        Mix_AllocateChannels(kChannels);
    };
    if (m_mixOpened) {
        // We fell back to the dummy driver earlier; now and then retry the
        // real device so a transient failure (busy card at startup) does not
        // leave the session silent forever.
        if (m_usingDummy) {
            const auto now = std::chrono::steady_clock::now();
            if (now - m_lastAudioRetry >= std::chrono::seconds(5)) {
                m_lastAudioRetry = now;
                Mix_CloseAudio();
                m_mixOpened = false;
                if (openAudioDevice(false)) {
                    m_usingDummy = false;
                    startUsing();
                    return true;
                }
                if (openAudioDevice(true)) {
                    startUsing();
                    return true;
                }
            }
        }
        return true;
    }
    if (openAudioDevice(false)) {
        m_usingDummy = false;
        startUsing();
        return true;
    }
    // No device (headless CI, --status, a container): fall back to the dummy
    // driver so the machine still runs and tests stay meaningful.
    if (openAudioDevice(true)) {
        m_usingDummy = true;
        m_lastAudioRetry = std::chrono::steady_clock::now();
        startUsing();
        return true;
    }
    setStatus(QStringLiteral("audio open failed: %1").arg(Mix_GetError()));
    return false;
}

void DrumModel::freeAllChunks()
{
    // SDL_mixer forbids freeing a chunk that a channel is still playing
    // (reloadSamples() can run mid-transport), so silence the mixer first.
    if (m_mixOpened) Mix_HaltChannel(-1);
    for (auto &lane : m_lanes) {
        for (auto &sample : lane) {
            if (sample.chunk) {
                Mix_FreeChunk(sample.chunk);
                sample.chunk = nullptr;
            }
            sample.loadTried = false;
            sample.ownedData.reset();
        }
    }
}

Mix_Chunk *DrumModel::ensureChunk(int lane, int index)
{
    if (lane < 0 || lane >= kLanes) return nullptr;
    auto &samples = m_lanes[lane];
    if (index < 0 || index >= static_cast<int>(samples.size())) return nullptr;
    Sample &sample = samples[static_cast<size_t>(index)];
    if (sample.chunk) return sample.chunk;
    if (sample.loadTried) return nullptr;
    if (!ensureAudio()) {
        sample.loadTried = true;
        return nullptr;
    }
    sample.loadTried = true;
    if (sample.synth) {
        StereoBuffer buf = synthBufferForLane(lane, kSampleRate);
        sample.ownedData = std::move(buf.data);
        sample.frames = buf.frames;
        sample.chunk = Mix_QuickLoad_RAW(reinterpret_cast<Uint8 *>(sample.ownedData.get()),
                                          buf.frames * 2 * static_cast<int>(sizeof(int16_t)));
        return sample.chunk;
    }
    sample.chunk = Mix_LoadWAV(sample.absPath.toStdString().c_str());
    return sample.chunk;
}

Mix_Chunk *DrumModel::chunkForLane(int lane)
{
    if (lane < 0 || lane >= kLanes) return nullptr;
    const int n = static_cast<int>(m_lanes[lane].size());
    if (n == 0) return nullptr;
    int start = m_currentIdx[lane];
    if (start < 0 || start >= n) start = 0;
    for (int i = 0; i < n; ++i) {
        const int idx = (start + i) % n;
        if (Mix_Chunk *chunk = ensureChunk(lane, idx)) {
            if (idx != m_currentIdx[lane]) {
                // The selected file would not load; move on to one that does.
                m_currentIdx[lane] = idx;
                refreshSampleIndices();
                refreshOutput();
            }
            return chunk;
        }
    }
    return nullptr;
}

int DrumModel::playChunk(Mix_Chunk *chunk, int volume)
{
    if (!chunk || !m_mixOpened) return -1;
    int ch = Mix_GroupAvailable(-1);
    if (ch < 0) {
        ch = m_stealChannel;
        m_stealChannel = (m_stealChannel + 1) % kChannels;
    }
    Mix_Volume(ch, std::clamp(volume, 0, 128));
    return Mix_PlayChannel(ch, chunk, 0);
}

bool DrumModel::loadSamples(const QStringList &preserveNames)
{
    freeAllChunks();
    for (auto &lane : m_lanes) lane.clear();
    m_currentIdx.fill(-1);
    m_realSampleCount = 0;
    m_usingSynth = false;
    m_samplesDir = samplesDir();

    QStringList files;
    QDirIterator it(m_samplesDir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (autodrums::isPlayableSampleFile(path)) files.append(path);
    }
    files.sort();

    std::array<int, kLanes> defaults;
    defaults.fill(-1);
    const QDir root(m_samplesDir);
    for (const QString &path : files) {
        if (!autodrums::isPlayableSampleFile(path)) continue;
        const int lane = autodrums::laneForSamplePath(path);
        if (lane < 0) continue;
        Sample sample;
        sample.relPath = root.relativeFilePath(path);
        sample.absPath = path;
        if (defaultLaneForBasename(QFileInfo(path).baseName().toLower()) == lane)
            defaults[lane] = static_cast<int>(m_lanes[lane].size());
        m_lanes[lane].push_back(std::move(sample));
        ++m_realSampleCount;
    }

    m_synthLaneCount = 0;
    for (int lane = 0; lane < kLanes; ++lane) {
        if (m_lanes[lane].empty()) {
            Sample synth;
            synth.synth = true;
            const char *names[] = {"kick", "snare", "hat", "crash", "tom", "ride", "ophat"};
            synth.relPath = QStringLiteral("<synth: %1>").arg(names[lane]);
            m_lanes[lane].push_back(std::move(synth));
            m_usingSynth = true;
            ++m_synthLaneCount;
        }
        int choice = defaults[lane] >= 0 ? defaults[lane] : 0;
        if (lane < preserveNames.size() && !preserveNames[lane].isEmpty()) {
            for (int i = 0; i < static_cast<int>(m_lanes[lane].size()); ++i) {
                if (m_lanes[lane][static_cast<size_t>(i)].relPath == preserveNames[lane]) {
                    choice = i;
                    break;
                }
            }
        }
        m_currentIdx[lane] = choice;
    }

    rebuildOptions();
    refreshSampleIndices();
    refreshOutput();
    emit samplesChanged();
    if (m_realSampleCount == 0)
        setStatus(QStringLiteral("No samples in %1 — synthetic kit active").arg(m_samplesDir));
    else if (m_synthLaneCount > 0)
        setStatus(QStringLiteral("Loaded %1 samples (+ synthetic kit for %2 empty lanes)")
                      .arg(m_realSampleCount)
                      .arg(m_synthLaneCount));
    else
        setStatus(QStringLiteral("Loaded %1 samples").arg(m_realSampleCount));
    return true;
}

void DrumModel::reloadSamples()
{
    QStringList preserve;
    for (int lane = 0; lane < kLanes; ++lane) {
        const int idx = m_currentIdx[lane];
        preserve.append(idx >= 0 && idx < static_cast<int>(m_lanes[lane].size())
                            ? m_lanes[lane][static_cast<size_t>(idx)].relPath
                            : QString());
    }
    loadSamples(preserve);
}

void DrumModel::rebuildOptions()
{
    m_sampleOptionsVar.clear();
    for (int lane = 0; lane < kLanes; ++lane) {
        QVariantList list;
        // Relative paths, not bare filenames: identically-named files from
        // different kits stay distinguishable in the picker.
        for (const auto &sample : m_lanes[lane]) list.append(sample.relPath);
        if (list.isEmpty()) list.append(QStringLiteral("<none>"));
        // QList<QVariant>::append(QVariantList) would flatten through a
        // QString conversion (one filename, which QML then iterates
        // character by character); fromValue keeps the list a list.
        m_sampleOptionsVar.append(QVariant::fromValue(list));
    }
    emit sampleOptionsChanged();
}

void DrumModel::refreshSampleIndices()
{
    m_sampleIndicesVar.clear();
    for (int lane = 0; lane < kLanes; ++lane) m_sampleIndicesVar.append(m_currentIdx[lane]);
    emit sampleIndicesChanged();
}

void DrumModel::pickRandomSamples()
{
    for (int lane = 0; lane < kLanes; ++lane) {
        const int n = static_cast<int>(m_lanes[lane].size());
        if (n == 0) {
            m_currentIdx[lane] = -1;
            continue;
        }
        int choice = static_cast<int>(std::uniform_int_distribution<int>(0, n - 1)(m_rng));
        if (n > 1 && choice == m_currentIdx[lane])
            choice = (choice + 1) % n;
        m_currentIdx[lane] = choice;
    }
    refreshSampleIndices();
    refreshOutput();
}

void DrumModel::playLane(int lane, double velocity, bool flash)
{
    if (lane < 0 || lane >= kLanes) return;
    Mix_Chunk *chunk = chunkForLane(lane);
    if (!chunk) return;
    const double laneVolume = std::clamp(m_volumes.value(lane, 1.0), 0.0, 1.0);
    const int vol = std::clamp(qRound(laneVolume * velocity * 128.0), 0, 128);
    if (playChunk(chunk, vol) < 0) return;
    if (flash) setHits(1 << lane, m_currentStep);
}

void DrumModel::playPad(int index)
{
    if (index >= 0 && index <= 6) playLane(index, 1.0);
    else if (index == 7) playSnareDelay();
}

void DrumModel::playSnareDelay()
{
    const int lane = 1;
    if (chunkForLane(lane) == nullptr) return;
    const double laneVolume = std::clamp(m_volumes.value(lane, 1.0), 0.0, 1.0);
    for (int i = 0; i < 4; ++i) {
        const int vol = std::clamp(qRound(laneVolume * 128.0 / std::pow(2.0, i)), 0, 128);
        QTimer::singleShot(i * 90, this, [this, lane, vol]() {
            if (Mix_Chunk *chunk = chunkForLane(lane)) playChunk(chunk, vol);
        });
    }
    setHits(1 << lane, m_currentStep);
}

void DrumModel::setHits(int mask, int step)
{
    m_hitMask = mask;
    m_hitStep = step;
    m_hitLane = -1;
    for (int lane = 0; lane < kLanes; ++lane) {
        if (mask & (1 << lane)) {
            m_hitLane = lane;
            break;
        }
    }
    emit hitChanged();
    const int serial = ++m_hitSerial;
    QTimer::singleShot(150, this, [this, serial]() {
        if (m_hitSerial == serial && m_hitMask != 0) {
            m_hitMask = 0;
            m_hitLane = -1;
            m_hitStep = -1;
            emit hitChanged();
        }
    });
}

int DrumModel::delayAfterStep(int step) const
{
    const double base = 60000.0 / m_bpm;
    const double factor = (step % 2 == 0) ? (1.0 + m_swing) : (1.0 - m_swing);
    return qMax(1, qRound(base * factor));
}

void DrumModel::onBeatTimeout()
{
    if (!m_playing) return;
    const auto now = std::chrono::steady_clock::now();
    const double baseMs = 60000.0 / m_bpm;
    // Resync instead of bursting catch-up beats after a stall (window drag,
    // suspend, debugger). Normal ticks accumulate on the deadline, so the
    // tempo does not drift the way a plain repeating QTimer does.
    if (now > m_deadline + std::chrono::milliseconds(static_cast<long long>(2.0 * baseMs)))
        m_deadline = now;
    playStep();
    const int played = (m_currentStep + kSteps - 1) % kSteps;
    m_deadline += std::chrono::milliseconds(delayAfterStep(played));
    const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(m_deadline - now);
    m_beatTimer.start(qMax(1LL, static_cast<long long>(wait.count())));
}

void DrumModel::playStep()
{
    const int step = m_currentStep;

    // Random silence rests the step (the pattern still advances).
    if (m_silenceAmount > 0.0 && roll() < m_silenceAmount) {
        m_currentStep = (step + 1) % kSteps;
        emit currentStepChanged();
        setHits(0, m_currentStep);
        return;
    }

    // "Random beat skip" steps over a beat, shifting the pattern instead
    // of muting it (same as the original player).
    int playStepIdx = step;
    if (m_skipAmount > 0.0 && roll() < m_skipAmount)
        playStepIdx = (playStepIdx + 1) % kSteps;

    if (m_samplesAmount > 0.0 && roll() < m_samplesAmount)
        pickRandomSamples();

    int mask = 0;
    for (int lane = 0; lane < kLanes; ++lane) {
        const QString &pattern = m_patterns[lane];
        const QChar ch = playStepIdx < pattern.size() ? pattern.at(playStepIdx) : QChar(' ');
        if (ch == QChar(' ')) continue;
        const bool accent = ch.isUpper();
        playLane(lane, accent ? 1.0 : 0.85, false);
        mask |= (1 << lane);
        if (lane == 0 && accent) {
            // The double-kick echo that 'K' has always meant.
            QTimer::singleShot(100, this, [this]() { playLane(0, 0.7, false); });
        }
    }

    m_currentStep = (playStepIdx + 1) % kSteps;
    emit currentStepChanged();
    setHits(mask, playStepIdx);
}

void DrumModel::playSaw()
{
    // Generated keys can be the very first action, so make sure the mixer is
    // open before asking it to play anything (and before QuickLoad_RAW).
    if (!ensureAudio()) return;
    const double freq =
        bassFrequencies.at(std::uniform_int_distribution<size_t>(0, bassFrequencies.size() - 1)(m_rng)) * 4.0;
    const int ms = 180;
    StereoBuffer buf = sawBuffer(freq, kSampleRate, ms);
    auto generated = std::make_unique<Generated>();
    generated->data = std::move(buf.data);
    generated->chunk = Mix_QuickLoad_RAW(reinterpret_cast<Uint8 *>(generated->data.get()),
                                          buf.frames * 2 * static_cast<int>(sizeof(int16_t)));
    if (!generated->chunk) return;
    Generated *raw = generated.get();
    m_generated.push_back(std::move(generated));
    playChunk(raw->chunk, 110);
    QTimer::singleShot(ms + 250, this, [this, raw]() {
        std::erase_if(m_generated, [raw](const std::unique_ptr<Generated> &g) { return g.get() == raw; });
    });
}

void DrumModel::playKick()
{
    if (!ensureAudio()) return;
    StereoBuffer buf = kickBuffer(kSampleRate);
    auto generated = std::make_unique<Generated>();
    generated->data = std::move(buf.data);
    generated->chunk = Mix_QuickLoad_RAW(reinterpret_cast<Uint8 *>(generated->data.get()),
                                          buf.frames * 2 * static_cast<int>(sizeof(int16_t)));
    if (!generated->chunk) return;
    Generated *raw = generated.get();
    m_generated.push_back(std::move(generated));
    playChunk(raw->chunk, 120);
    QTimer::singleShot(700, this, [this, raw]() {
        std::erase_if(m_generated, [raw](const std::unique_ptr<Generated> &g) { return g.get() == raw; });
    });
    setHits(1 << 0, m_currentStep);
}

QString DrumModel::snapshotGrid() const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("grid"), QJsonArray::fromStringList(patternsToList(m_patterns)));
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

void DrumModel::pushUndo()
{
    pushUndoSnapshot(snapshotGrid());
}

void DrumModel::pushUndoSnapshot(const QString &snapshot)
{
    m_undo.append(snapshot);
    if (m_undo.size() > 100) m_undo.removeFirst();
    m_redo.clear();
    emit historyChanged();
}

void DrumModel::restoreGrid(const QString &snapshot)
{
    const auto obj = QJsonDocument::fromJson(snapshot.toUtf8()).object();
    const auto lines = obj.value(QStringLiteral("grid")).toArray();
    if (lines.size() != kLanes) return;
    QStringList patterns;
    for (const auto &v : lines) {
        const QString p = v.toString();
        if (p.size() != kSteps) return;
        patterns.append(p);
    }
    m_patterns.clear();
    for (int lane = 0; lane < kLanes; ++lane) m_patterns.append(sanitizePattern(patterns[lane], lane));
    m_gridVar = gridToVariant();
    emit gridChanged();
}

int DrumModel::cellState(int lane, int step) const
{
    if (lane < 0 || lane >= kLanes || step < 0 || step >= kSteps) return 0;
    const QChar ch = m_patterns[lane].at(step);
    if (ch == QChar(' ')) return 0;
    return ch.isUpper() ? 2 : 1;
}

void DrumModel::setCellChar(int lane, int step, QChar ch)
{
    if (lane < 0 || lane >= kLanes || step < 0 || step >= kSteps) return;
    QString &pattern = m_patterns[lane];
    if (step >= pattern.size()) pattern = pattern.leftJustified(kSteps, QChar(' '));
    pattern[step] = ch;
}

void DrumModel::toggleCell(int lane, int step)
{
    const int next = (cellState(lane, step) + 1) % 3;
    pushUndo();
    setCellState(lane, step, next);
}

void DrumModel::beginStroke()
{
    m_strokeSnapshot = snapshotGrid();
}

void DrumModel::setCellState(int lane, int step, int state)
{
    if (lane < 0 || lane >= kLanes || step < 0 || step >= kSteps) return;
    QChar ch = QChar(' ');
    if (state == 1) ch = QChar::fromLatin1(laneChars[lane]);
    else if (state == 2) ch = QChar::fromLatin1(laneChars[lane]).toUpper();
    setCellChar(lane, step, ch);
    commitGrid();
}

void DrumModel::endStroke()
{
    if (!m_strokeSnapshot.isEmpty() && m_strokeSnapshot != snapshotGrid())
        pushUndoSnapshot(m_strokeSnapshot);
    m_strokeSnapshot.clear();
}

QVariantList DrumModel::gridToVariant() const
{
    QVariantList lanes;
    for (const auto &pattern : m_patterns) lanes.append(pattern);
    return lanes;
}

void DrumModel::commitGrid()
{
    m_gridVar = gridToVariant();
    emit gridChanged();
    // A hand-edited/generated grid is no longer the style last loaded;
    // loadStyle()/loadPreset() go through fromJson(), not here, so this
    // does not clear the name they are about to set.
    if (!m_style.isEmpty()) {
        m_style.clear();
        emit styleChanged();
    }
    emit historyChanged();
}

void DrumModel::randomizePattern()
{
    pushUndo();
    // Per-lane, per-step probabilities: random, but anchored where the ear
    // expects the beat (kick on quarters, snare on 2 & 4, hats in eighths,
    // a tom fill at the end of the bar) instead of uniform static.
    static const double density[kLanes][kSteps] = {
        // kick
        {0.90, 0.03, 0.12, 0.03, 0.55, 0.03, 0.12, 0.05, 0.90, 0.03, 0.12, 0.05, 0.55, 0.05, 0.12, 0.08},
        // snare
        {0.02, 0.01, 0.02, 0.05, 0.92, 0.01, 0.02, 0.25, 0.02, 0.01, 0.02, 0.05, 0.92, 0.01, 0.03, 0.25},
        // closed hat
        {0.55, 0.18, 0.60, 0.18, 0.60, 0.18, 0.60, 0.22, 0.60, 0.18, 0.60, 0.18, 0.60, 0.22, 0.65, 0.25},
        // crash
        {0.35, 0.01, 0.01, 0.01, 0.01, 0.01, 0.01, 0.01, 0.02, 0.01, 0.01, 0.01, 0.01, 0.01, 0.01, 0.01},
        // tom
        {0.03, 0.01, 0.01, 0.01, 0.01, 0.01, 0.01, 0.01, 0.01, 0.01, 0.01, 0.01, 0.02, 0.02, 0.30, 0.35},
        // ride
        {0.25, 0.08, 0.30, 0.08, 0.30, 0.08, 0.30, 0.10, 0.30, 0.08, 0.30, 0.08, 0.30, 0.10, 0.35, 0.10},
        // open hat
        {0.02, 0.01, 0.15, 0.01, 0.02, 0.01, 0.15, 0.01, 0.02, 0.01, 0.15, 0.01, 0.02, 0.01, 0.10, 0.02},
    };
    for (int lane = 0; lane < kLanes; ++lane) {
        for (int step = 0; step < kSteps; ++step) {
            const bool hit = roll() < density[lane][step];
            setCellChar(lane, step, hit ? QChar::fromLatin1(laneChars[lane]) : QChar(' '));
        }
    }
    commitGrid();
}

void DrumModel::undo()
{
    if (m_undo.isEmpty()) return;
    m_redo.append(snapshotGrid());
    restoreGrid(m_undo.last());
    m_undo.removeLast();
    emit historyChanged();
}

void DrumModel::redo()
{
    if (m_redo.isEmpty()) return;
    m_undo.append(snapshotGrid());
    restoreGrid(m_redo.last());
    m_redo.removeLast();
    emit historyChanged();
}

QStringList DrumModel::listPresets()
{
    QStringList names;
    const QDir dir(m_configPath + "/presets");
    if (dir.exists()) {
        for (const auto &entry : dir.entryList({QStringLiteral("*.json")}, QDir::Files))
            names.append(QFileInfo(entry).completeBaseName());
    }
    names.removeDuplicates();
    names.sort();
    return names;
}

QString DrumModel::presetPath(const QString &name) const
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || trimmed == "." || trimmed == ".." ||
        trimmed.contains('/') || trimmed.contains('\\'))
        return {};
    return m_configPath + "/presets/" + trimmed + ".json";
}

void DrumModel::savePreset(const QString &name)
{
    const QString path = presetPath(name);
    if (path.isEmpty()) {
        setStatus(QStringLiteral("Invalid preset name"));
        return;
    }
    QDir().mkpath(m_configPath + "/presets");
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        setStatus(QStringLiteral("Could not save preset: %1").arg(name.trimmed()));
        return;
    }
    file.write(QJsonDocument(toJson()).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        setStatus(QStringLiteral("Could not save preset: %1").arg(name.trimmed()));
        return;
    }
    m_preset = name.trimmed();
    setStatus(QStringLiteral("Saved preset %1").arg(m_preset));
    emit presetChanged();
    m_presets = listPresets();
    emit presetsChanged();
}

void DrumModel::loadPreset(const QString &name)
{
    const QString path = presetPath(name);
    if (path.isEmpty()) {
        setStatus(QStringLiteral("Invalid preset name"));
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        setStatus(QStringLiteral("Preset not found: %1").arg(name.trimmed()));
        return;
    }
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        setStatus(QStringLiteral("Could not read preset: %1").arg(name.trimmed()));
        return;
    }
    pushUndo();
    fromJson(doc.object());
    m_preset = name.trimmed();
    setStatus(QStringLiteral("Loaded preset %1").arg(m_preset));
    emit presetChanged();
    // A user preset and a built-in style cannot both own the grid.
    if (!m_style.isEmpty()) {
        m_style.clear();
        emit styleChanged();
    }
}

void DrumModel::deletePreset(const QString &name)
{
    const QString path = presetPath(name);
    if (path.isEmpty()) {
        setStatus(QStringLiteral("Invalid preset name"));
        return;
    }
    if (!QFile::remove(path)) {
        setStatus(QStringLiteral("Preset not found: %1").arg(name.trimmed()));
        return;
    }
    if (m_preset == name.trimmed()) {
        m_preset.clear();
        emit presetChanged();
    }
    setStatus(QStringLiteral("Deleted preset %1").arg(name.trimmed()));
    m_presets = listPresets();
    emit presetsChanged();
}

QStringList DrumModel::styleNames() const
{
    QStringList names;
    for (const auto &style : kBuiltinStyles) names.append(QString::fromLatin1(style.name));
    return names;
}

void DrumModel::loadStyle(const QString &name)
{
    const QString trimmed = name.trimmed();
    const BuiltinStyle *match = nullptr;
    for (const auto &style : kBuiltinStyles) {
        if (trimmed.compare(QString::fromLatin1(style.name), Qt::CaseInsensitive) == 0) {
            match = &style;
            break;
        }
    }
    if (!match) {
        setStatus(QStringLiteral("Unknown style: %1").arg(trimmed));
        return;
    }
    QStringList patterns;
    for (int lane = 0; lane < kLanes; ++lane)
        patterns.append(QString::fromLatin1(match->patterns[lane]));
    if (!validPatterns(patterns)) {
        setStatus(QStringLiteral("Invalid style: %1").arg(QString::fromLatin1(match->name)));
        return;
    }
    // Reuse the preset/settings path so clamping and lane sanitising apply
    // exactly as they do to a loaded preset; the object carries no
    // samples/volumes keys, so those selections are left alone.
    pushUndo();
    QJsonObject obj;
    obj.insert(QStringLiteral("grid"), QJsonArray::fromStringList(patterns));
    obj.insert(QStringLiteral("bpm"), match->musicalBpm * 4.0); // steps/min
    obj.insert(QStringLiteral("swing"), match->swing);
    obj.insert(QStringLiteral("skipAmount"), match->skipAmount);
    obj.insert(QStringLiteral("silenceAmount"), match->silenceAmount);
    obj.insert(QStringLiteral("samplesAmount"), match->samplesAmount);
    fromJson(obj);
    if (!m_preset.isEmpty()) {
        m_preset.clear();
        emit presetChanged();
    }
    const QString canonical = QString::fromLatin1(match->name);
    if (m_style != canonical) {
        m_style = canonical;
        emit styleChanged();
    }
    setStatus(QStringLiteral("Loaded style %1").arg(m_style));
}

void DrumModel::outputIndices()
{
    refreshOutput();
    setStatus(QStringLiteral("Samples: %1").arg(m_output));
}

void DrumModel::refreshOutput()
{
    static const char *names[] = {"k", "s", "hh", "c", "t", "r", "oh"};
    QStringList parts;
    for (int lane = 0; lane < kLanes; ++lane) {
        const int idx = m_currentIdx[lane];
        const QString name = idx >= 0 && idx < static_cast<int>(m_lanes[lane].size())
                                 ? QFileInfo(m_lanes[lane][static_cast<size_t>(idx)].relPath).fileName()
                                 : QStringLiteral("<none>");
        parts << QStringLiteral("%1:%2").arg(names[lane], name);
    }
    m_output = parts.join(QStringLiteral("  "));
    emit outputChanged();
}

QJsonObject DrumModel::toJson() const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("version"), 2);
    obj.insert(QStringLiteral("grid"), QJsonArray::fromStringList(patternsToList(m_patterns)));
    obj.insert(QStringLiteral("bpm"), m_bpm);
    obj.insert(QStringLiteral("swing"), m_swing);
    obj.insert(QStringLiteral("skipAmount"), m_skipAmount);
    obj.insert(QStringLiteral("silenceAmount"), m_silenceAmount);
    obj.insert(QStringLiteral("samplesAmount"), m_samplesAmount);
    QJsonArray volumes;
    for (double v : m_volumes) volumes.append(v);
    obj.insert(QStringLiteral("volumes"), volumes);
    // Sample identities, not positions: presets keep pointing at the same
    // files even if the library grows or is reorganised.
    QJsonArray samples;
    for (int lane = 0; lane < kLanes; ++lane) {
        const int idx = m_currentIdx[lane];
        samples.append(idx >= 0 && idx < static_cast<int>(m_lanes[lane].size())
                           ? m_lanes[lane][static_cast<size_t>(idx)].relPath
                           : QString());
    }
    obj.insert(QStringLiteral("samples"), samples);
    return obj;
}

void DrumModel::fromJson(const QJsonObject &obj)
{
    bool gridChangedNow = false;
    if (obj.contains(QStringLiteral("grid"))) {
        QStringList patterns;
        const QJsonArray gridArray = obj.value(QStringLiteral("grid")).toArray();
        for (const auto &v : gridArray) patterns.append(v.toString());
        if (validPatterns(patterns)) {
            m_patterns.clear();
            for (int lane = 0; lane < kLanes; ++lane) m_patterns.append(sanitizePattern(patterns[lane], lane));
            m_gridVar = gridToVariant();
            gridChangedNow = true;
        }
    }

    if (obj.contains(QStringLiteral("bpm")))
        m_bpm = std::clamp(obj.value(QStringLiteral("bpm")).toDouble(m_bpm), 20.0, 1000.0);
    if (obj.contains(QStringLiteral("swing")))
        m_swing = std::clamp(obj.value(QStringLiteral("swing")).toDouble(m_swing), 0.0, 0.5);

    // Amounts win; legacy presets/settings only stored the on/off booleans.
    if (obj.contains(QStringLiteral("skipAmount")))
        m_skipAmount = std::clamp(obj.value(QStringLiteral("skipAmount")).toDouble(m_skipAmount), 0.0, 1.0);
    else if (obj.contains(QStringLiteral("randomSkip")))
        m_skipAmount = obj.value(QStringLiteral("randomSkip")).toBool() ? kDefaultSkipAmount : 0.0;
    if (obj.contains(QStringLiteral("silenceAmount")))
        m_silenceAmount = std::clamp(obj.value(QStringLiteral("silenceAmount")).toDouble(m_silenceAmount), 0.0, 1.0);
    else if (obj.contains(QStringLiteral("randomSilence")))
        m_silenceAmount = obj.value(QStringLiteral("randomSilence")).toBool() ? kDefaultSilenceAmount : 0.0;
    if (obj.contains(QStringLiteral("samplesAmount")))
        m_samplesAmount = std::clamp(obj.value(QStringLiteral("samplesAmount")).toDouble(m_samplesAmount), 0.0, 1.0);
    else if (obj.contains(QStringLiteral("randomSamples")))
        m_samplesAmount = obj.value(QStringLiteral("randomSamples")).toBool() ? kDefaultSamplesAmount : 0.0;

    if (obj.contains(QStringLiteral("volumes"))) {
        const QJsonArray arr = obj.value(QStringLiteral("volumes")).toArray();
        for (int lane = 0; lane < std::min<int>(arr.size(), kLanes); ++lane) {
            const double clamped = std::clamp(arr.at(lane).toDouble(m_volumes[lane]), 0.0, 1.0);
            m_volumes[lane] = clamped;
        }
        m_volumesVar.clear();
        for (double v : m_volumes) m_volumesVar.append(v);
        emit volumesChanged();
    }

    if (obj.contains(QStringLiteral("samples"))) {
        const QJsonArray arr = obj.value(QStringLiteral("samples")).toArray();
        for (int lane = 0; lane < std::min<int>(arr.size(), kLanes); ++lane) {
            const QJsonValue entry = arr.at(lane);
            if (entry.isString()) {
                const QString wanted = entry.toString();
                const QString wantedBase = QFileInfo(wanted).fileName();
                for (int i = 0; i < static_cast<int>(m_lanes[lane].size()); ++i) {
                    const QString rel = m_lanes[lane][static_cast<size_t>(i)].relPath;
                    if (rel == wanted || QFileInfo(rel).fileName() == wantedBase) {
                        m_currentIdx[lane] = i;
                        break;
                    }
                }
            } else if (entry.isDouble()) {
                // Legacy presets stored positions in the lane list.
                const int choice = entry.toInt(-1);
                if (choice >= 0 && choice < static_cast<int>(m_lanes[lane].size()))
                    m_currentIdx[lane] = choice;
            }
        }
    }

    if (gridChangedNow) emit gridChanged();
    emit bpmChanged();
    emit swingChanged();
    emit randomChanged();
    refreshSampleIndices();
    refreshOutput();
}

void DrumModel::setBpm(double value)
{
    value = std::clamp(value, 20.0, 1000.0);
    if (fuzzyEq(m_bpm, value)) return;
    m_bpm = value;
    emit bpmChanged();
}

void DrumModel::setSwing(double value)
{
    value = std::clamp(value, 0.0, 0.5);
    if (fuzzyEq(m_swing, value)) return;
    m_swing = value;
    emit swingChanged();
}

void DrumModel::setPlaying(bool value)
{
    if (m_playing == value) return;
    m_playing = value;
    if (value) {
        m_deadline = std::chrono::steady_clock::now();
        m_beatTimer.start(0);
    } else {
        m_beatTimer.stop();
    }
    emit playingChanged();
}

void DrumModel::setRandomSkip(bool value)
{
    setSkipAmount(value ? kDefaultSkipAmount : 0.0);
}

void DrumModel::setRandomSilence(bool value)
{
    setSilenceAmount(value ? kDefaultSilenceAmount : 0.0);
}

void DrumModel::setRandomSamples(bool value)
{
    setSamplesAmount(value ? kDefaultSamplesAmount : 0.0);
}

void DrumModel::setSkipAmount(double value)
{
    value = std::clamp(value, 0.0, 1.0);
    if (fuzzyEq(m_skipAmount, value)) return;
    m_skipAmount = value;
    emit randomChanged();
}

void DrumModel::setSilenceAmount(double value)
{
    value = std::clamp(value, 0.0, 1.0);
    if (fuzzyEq(m_silenceAmount, value)) return;
    m_silenceAmount = value;
    emit randomChanged();
}

void DrumModel::setSamplesAmount(double value)
{
    value = std::clamp(value, 0.0, 1.0);
    if (fuzzyEq(m_samplesAmount, value)) return;
    m_samplesAmount = value;
    emit randomChanged();
}

void DrumModel::setGrid(const QVariantList &grid)
{
    if (grid.size() != kLanes) return;
    QStringList patterns;
    for (int lane = 0; lane < kLanes; ++lane) {
        const auto steps = grid[lane].toList();
        if (steps.size() != stepCount()) return;
        QString pattern;
        for (const auto &step : steps) {
            QChar ch = QChar(' ');
            switch (step.userType()) {
            case QMetaType::Bool:
                ch = step.toBool() ? QChar::fromLatin1(laneChars[lane]) : QChar(' ');
                break;
            case QMetaType::Int:
                ch = step.toInt() != 0 ? QChar::fromLatin1(laneChars[lane]) : QChar(' ');
                break;
            case QMetaType::QString: {
                const QString s = step.toString();
                if (!s.isEmpty()) ch = s.at(0);
                break;
            }
            case QMetaType::QChar:
                ch = step.toChar();
                break;
            default:
                break;
            }
            pattern.append(ch);
        }
        patterns.append(sanitizePattern(pattern, lane));
    }
    pushUndo();
    m_patterns.clear();
    for (const auto &p : patterns) m_patterns.append(p);
    m_gridVar = gridToVariant();
    emit gridChanged();
}

void DrumModel::setVolumes(const QVariantList &volumes)
{
    if (volumes.size() != kLanes) return;
    m_volumesVar.clear();
    for (int lane = 0; lane < kLanes; ++lane) {
        const double clamped = std::clamp(volumes[lane].toDouble(), 0.0, 1.0);
        m_volumes[lane] = clamped;
        m_volumesVar.append(clamped);
    }
    emit volumesChanged();
}

void DrumModel::setSampleIndices(const QVariantList &indices)
{
    if (indices.size() != kLanes) return;
    for (int lane = 0; lane < kLanes; ++lane) {
        const int choice = indices[lane].toInt();
        if (choice >= 0 && choice < static_cast<int>(m_lanes[lane].size()))
            m_currentIdx[lane] = choice;
    }
    refreshSampleIndices();
    refreshOutput();
}

void DrumModel::setPreset(const QString &name)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        if (!m_preset.isEmpty()) {
            m_preset.clear();
            emit presetChanged();
        }
        return;
    }
    if (trimmed != m_preset) loadPreset(trimmed);
}

void DrumModel::setStyle(const QString &name)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        if (!m_style.isEmpty()) {
            m_style.clear();
            emit styleChanged();
        }
        return;
    }
    // Like setPreset(): reassigning the current style is a no-op here;
    // loadStyle() is the explicit reload.
    if (trimmed.compare(m_style, Qt::CaseInsensitive) != 0) loadStyle(trimmed);
}

void DrumModel::togglePlay() { setPlaying(!m_playing); }

void DrumModel::tapTempo()
{
    const auto now = std::chrono::steady_clock::now();
    if (!m_tapTimes.empty() && now - m_tapTimes.back() > std::chrono::seconds(2))
        m_tapTimes.clear();
    m_tapTimes.push_back(now);
    if (m_tapTimes.size() > 6) m_tapTimes.erase(m_tapTimes.begin());
    if (m_tapTimes.size() < 2) return;
    double totalMs = 0.0;
    for (size_t i = 1; i < m_tapTimes.size(); ++i)
        totalMs += std::chrono::duration_cast<std::chrono::milliseconds>(m_tapTimes[i] - m_tapTimes[i - 1]).count();
    const double avgMs = totalMs / static_cast<double>(m_tapTimes.size() - 1);
    if (avgMs > 0.0) setMusicalBpm(60000.0 / avgMs);
}

void DrumModel::randomizeSamples() { pickRandomSamples(); }

void DrumModel::fixSamples()
{
    // Stop swapping samples but keep the skip/silence amounts the user set.
    setSamplesAmount(0.0);
    setPlaying(true);
    setStatus(QStringLiteral("Samples fixed"));
}

void DrumModel::setVolume(int lane, double volume)
{
    if (lane < 0 || lane >= kLanes) return;
    const double v = std::clamp(volume, 0.0, 1.0);
    if (fuzzyEq(m_volumes[lane], v)) return;
    m_volumes[lane] = v;
    if (m_volumesVar.size() != kLanes) {
        m_volumesVar.clear();
        for (double val : m_volumes) m_volumesVar.append(val);
    } else {
        m_volumesVar[lane] = v;
    }
    emit volumesChanged();
}

void DrumModel::setSample(int lane, int index)
{
    if (lane < 0 || lane >= kLanes) return;
    if (index < 0 || index >= static_cast<int>(m_lanes[lane].size())) return;
    m_currentIdx[lane] = index;
    refreshSampleIndices();
    refreshOutput();
}

void DrumModel::setCurrentStep(int step)
{
    step = ((step % kSteps) + kSteps) % kSteps;
    if (step == m_currentStep) return;
    m_currentStep = step;
    emit currentStepChanged();
}

void DrumModel::clearGrid()
{
    pushUndo();
    for (auto &p : m_patterns) p = QString(kSteps, QChar(' '));
    commitGrid();
}

void DrumModel::seed()
{
    pushUndo();
    m_patterns = {
        QStringLiteral("k   k   Kk  k   "),
        QStringLiteral("  s           s "),
        QStringLiteral(" h h hhh  hh h h"),
        QStringLiteral("        c       "),
        QStringLiteral("t               "),
        QStringLiteral("  r             "),
        QStringLiteral("    o           ")
    };
    for (int lane = 0; lane < kLanes; ++lane)
        m_patterns[lane] = sanitizePattern(m_patterns[lane], lane);
    commitGrid();
}

void DrumModel::setStatus(const QString &status)
{
    if (m_status == status) return;
    m_status = status;
    emit statusChanged();
}

void DrumModel::loadSettings()
{
    QSettings settings(m_configPath + "/settings.ini", QSettings::IniFormat);
    if (settings.contains(QStringLiteral("state"))) {
        const auto doc = QJsonDocument::fromJson(settings.value(QStringLiteral("state")).toString().toUtf8());
        if (doc.isObject()) {
            fromJson(doc.object());
            return;
        }
    }
    // Legacy layout: one INI key per field. Patterns are space-padded
    // strings, which INI round-trips may trim, so the grid moves into the
    // JSON blob above; everything else is migrated once, here.
    if (settings.contains(QStringLiteral("grid"))) {
        const QStringList lines = settings.value(QStringLiteral("grid")).toStringList();
        if (validPatterns(lines)) {
            m_patterns.clear();
            for (int lane = 0; lane < kLanes; ++lane) m_patterns.append(sanitizePattern(lines[lane], lane));
            m_gridVar = gridToVariant();
        }
    }
    if (settings.contains(QStringLiteral("bpm")))
        setBpm(settings.value(QStringLiteral("bpm")).toDouble());
    if (settings.contains(QStringLiteral("randomSkip")))
        setRandomSkip(settings.value(QStringLiteral("randomSkip")).toBool());
    if (settings.contains(QStringLiteral("randomSilence")))
        setRandomSilence(settings.value(QStringLiteral("randomSilence")).toBool());
    if (settings.contains(QStringLiteral("randomSamples")))
        setRandomSamples(settings.value(QStringLiteral("randomSamples")).toBool());
    if (settings.contains(QStringLiteral("volumes")))
        setVolumes(settings.value(QStringLiteral("volumes")).toList());
    if (settings.contains(QStringLiteral("samples")))
        setSampleIndices(settings.value(QStringLiteral("samples")).toList());
}

void DrumModel::saveSettings()
{
    if (m_configPath.isEmpty()) return;
    QSettings settings(m_configPath + "/settings.ini", QSettings::IniFormat);
    // One JSON blob: the pattern's leading spaces and every other field
    // survive the INI round-trip exactly.
    settings.setValue(QStringLiteral("state"),
                      QString::fromUtf8(QJsonDocument(toJson()).toJson(QJsonDocument::Compact)));
    for (const char *key : {"grid", "bpm", "randomSkip", "randomSilence", "randomSamples", "volumes", "samples"})
        settings.remove(QString::fromLatin1(key));
    settings.sync();
}
