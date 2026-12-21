#include "core.h"

#include <QDir>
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
#include <cmath>
#include <cctype>
#include <filesystem>
#include <string>
#include <vector>

namespace {

template <typename Iter, typename RandomGenerator>
Iter select_randomly(Iter start, Iter end, RandomGenerator &g)
{
    std::uniform_int_distribution<std::ptrdiff_t> dis(0, std::distance(start, end) - 1);
    std::advance(start, dis(g));
    return start;
}

bool hasSuffix(const std::string &full, const std::string &ending)
{
    return full.size() >= ending.size() &&
           full.compare(full.size() - ending.size(), ending.size(), ending) == 0;
}

bool iContains(const std::string &haystack, const std::string &needle)
{
    std::string lower = haystack;
    std::string need = needle;
    auto toLower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
    std::transform(lower.begin(), lower.end(), lower.begin(), toLower);
    std::transform(need.begin(), need.end(), need.begin(), toLower);
    return lower.find(need) != std::string::npos;
}

std::vector<std::string> findFiles(const std::string &path, const std::string &ext)
{
    std::vector<std::string> out;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return out;
    for (auto it = std::filesystem::recursive_directory_iterator(
             path, std::filesystem::directory_options::skip_permission_denied, ec);
         it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        if (it->is_regular_file(ec) && hasSuffix(it->path().string(), ext))
            out.push_back(it->path().string());
    }
    std::sort(out.begin(), out.end());
    return out;
}

const std::vector<double> bassFrequencies = {
    16.35, 17.32, 18.35, 19.45, 20.60, 21.83, 23.12, 24.50,
    25.96, 27.50, 29.14, 30.87
};

int16_t *generateSawtoothWave(double freq, int sampleRate, int durationMs, double cutoffFreq = 500.0)
{
    const int amplitude = 32767;
    const int total = sampleRate * durationMs / 1000;
    auto *wave = new int16_t[total];
    const double rc = 1.0 / (cutoffFreq * 2 * M_PI);
    const double dt = 1.0 / sampleRate;
    const double alpha = dt / (rc + dt);
    double previous = 0.0;
    for (int i = 0; i < total; ++i) {
        const double period = static_cast<double>(sampleRate) / freq;
        double sample = 2.0 * (std::fmod(i, period) / period - 0.5);
        sample = alpha * sample + (1.0 - alpha) * previous;
        previous = sample;
        wave[i] = static_cast<int16_t>(amplitude * sample);
    }
    return wave;
}

int16_t *generateKickDrum(int sampleRate, int durationMs)
{
    const int amplitude = 32767;
    const int total = sampleRate * durationMs / 1000;
    auto *wave = new int16_t[total];
    for (int i = 0; i < total; ++i) {
        const double t = i / static_cast<double>(sampleRate);
        const double f = 120.0 + (60.0 - 120.0) * (i / static_cast<double>(total));
        const double env = amplitude * std::exp(-0.3 * t);
        wave[i] = static_cast<int16_t>(env * std::sin(2 * M_PI * f * t));
    }
    return wave;
}

// Returns the lane a filename belongs to, or -1 when it is not a drum hit.
int laneForFilename(const std::string &filename)
{
    if (iContains(filename, "kick")) return 0;
    if (iContains(filename, "snare") || iContains(filename, "snr")) return 1;
    if (iContains(filename, "clhat")) return 2;
    if (iContains(filename, "crash") && !iContains(filename, "noise")) return 3;
    if (iContains(filename, "tom")) return 4;
    if (iContains(filename, "ride")) return 5;
    if (iContains(filename, "ophat")) return 6;

    // A few defaults do not contain their lane's keyword (the ride default is
    // called "Cymbal"), so recognise the specific default files as well.
    if (iContains(filename, "cycdh_eleck01-kick02")) return 0;
    if (iContains(filename, "acoustic snare-02")) return 1;
    if (iContains(filename, "cycdh_sab_clhat-10")) return 2;
    if (iContains(filename, "cycdh_trashe-01")) return 3;
    if (iContains(filename, "cycdh_k3tom-01")) return 4;
    if (iContains(filename, "cycdh_eleck01-cymbal")) return 5;
    if (iContains(filename, "cycdh_k3ophat-01")) return 6;
    return -1;
}

int defaultLaneForFilename(const std::string &filename)
{
    if (iContains(filename, "cycdh_eleck01-kick02")) return 0;
    if (iContains(filename, "acoustic snare-02")) return 1;
    if (iContains(filename, "cycdh_sab_clhat-10")) return 2;
    if (iContains(filename, "cycdh_trashe-01")) return 3;
    if (iContains(filename, "cycdh_k3tom-01")) return 4;
    if (iContains(filename, "cycdh_eleck01-cymbal")) return 5;
    if (iContains(filename, "cycdh_k3ophat-01")) return 6;
    return -1;
}

QStringList patternsToList(const QVector<QString> &patterns)
{
    QStringList list;
    list.reserve(patterns.size());
    for (const auto &p : patterns) list.append(p);
    return list;
}

bool validPatterns(const QStringList &patterns)
{
    if (patterns.size() != 7) return false;
    for (const auto &p : patterns) {
        if (p.size() != 16) return false;
    }
    return true;
}

const char laneChars[7] = {'k', 's', 'h', 'c', 't', 'r', 'o'};

} // namespace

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
    m_sampleNames.resize(7);
    m_laneSamples.resize(7);
    m_current.fill(-1, 7);
    m_sampleIndices.fill(-1, 7);

    m_gridVar = gridToVariant();
    m_volumesVar.clear();
    for (double v : m_volumes) m_volumesVar.append(v);
    m_sampleIndicesVar.clear();
    for (int i = 0; i < 7; ++i) m_sampleIndicesVar.append(-1);

    m_beatTimer.setTimerType(Qt::PreciseTimer);
    m_beatTimer.setInterval(qMax(1, qRound(60000.0 / m_bpm)));
    connect(&m_beatTimer, &QTimer::timeout, this, &DrumModel::playBeat);

    m_configPath = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + "/autodrums";
    QDir().mkpath(m_configPath);
    m_presets = listPresets();

    loadSamples();
    rebuildOptions();
    refreshSampleIndices();
    refreshOutput();
    loadSettings();
}

DrumModel::~DrumModel()
{
    m_beatTimer.stop();
    saveSettings();
    for (auto *chunk : m_samples) Mix_FreeChunk(chunk);
    m_samples.clear();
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
    const QStringList candidates = {
        appData + QStringLiteral("/samples"),
        QDir::homePath() + QStringLiteral("/.var/app/io.github.wegweg7979.autodrums/data/autodrums/samples"),
        QDir::currentPath() + QStringLiteral("/musicradar-drum-samples")
    };
    for (const QString &candidate : candidates) {
        const QDir dir(candidate);
        if (dir.exists() && !dir.entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot).isEmpty())
            return candidate;
    }
    return candidates.first();
}

bool DrumModel::loadSamples()
{
    m_sampleNames.clear();
    m_sampleNames.resize(7);
    m_laneSamples.clear();
    m_laneSamples.resize(7);
    m_current.fill(-1, 7);
    m_sampleIndices.fill(-1, 7);
    for (auto *chunk : m_samples) Mix_FreeChunk(chunk);
    m_samples.clear();

    if (!m_sdlOpened) {
        if (SDL_Init(SDL_INIT_AUDIO) != 0) {
            setStatus(QStringLiteral("SDL audio init failed: %1").arg(SDL_GetError()));
            return false;
        }
        m_sdlOpened = true;
    }
    if (!m_mixOpened) {
        if (Mix_OpenAudio(22050, AUDIO_S16SYS, 1, 512) < 0) {
            setStatus(QStringLiteral("audio open failed: %1").arg(Mix_GetError()));
            return false;
        }
        m_mixOpened = true;
        Mix_AllocateChannels(32);
    }

    const QString dir = samplesDir();
    const std::vector<std::string> files = findFiles(dir.toStdString(), ".wav");
    if (files.empty()) {
        setStatus(QStringLiteral("No samples in %1 — run fetch-samples.sh").arg(dir));
        return false;
    }

    QVector<int> defaultIndices(7, -1);
    for (const auto &filename : files) {
        if (iContains(filename, "bpm") || iContains(filename, "loop")) continue;
        const int lane = laneForFilename(filename);
        if (lane < 0) continue;

        Mix_Chunk *chunk = Mix_LoadWAV(filename.c_str());
        if (!chunk) continue;

        const int index = static_cast<int>(m_samples.size());
        m_samples.push_back(chunk);
        m_laneSamples[lane].push_back(index);
        m_sampleNames[lane].append(QFileInfo(QString::fromStdString(filename)).fileName());

        if (defaultLaneForFilename(filename) == lane) defaultIndices[lane] = index;
    }

    if (m_samples.empty()) {
        setStatus(QStringLiteral("No playable drum samples in %1").arg(dir));
        return false;
    }

    for (int lane = 0; lane < 7; ++lane) {
        if (m_laneSamples[lane].isEmpty()) {
            m_current[lane] = -1;
            continue;
        }
        const int def = defaultIndices[lane];
        if (def >= 0 && m_laneSamples[lane].contains(def))
            m_current[lane] = def;
        else
            m_current[lane] = m_laneSamples[lane].first();
    }

    setStatus(QStringLiteral("Loaded %1 samples").arg(m_samples.size()));
    return true;
}

void DrumModel::rebuildOptions()
{
    m_sampleOptionsVar.clear();
    for (int lane = 0; lane < 7; ++lane) {
        QVariantList list;
        if (m_sampleNames.value(lane).isEmpty())
            list.append(QStringLiteral("<none>"));
        else
            for (const auto &name : m_sampleNames[lane]) list.append(name);
        m_sampleOptionsVar.append(list);
    }
    emit sampleOptionsChanged();
}

void DrumModel::refreshSampleIndices()
{
    m_sampleIndices.resize(7);
    m_sampleIndicesVar.clear();
    for (int lane = 0; lane < 7; ++lane) {
        const int raw = m_current.value(lane, -1);
        const int choice = raw < 0 ? -1 : m_laneSamples.value(lane).indexOf(raw);
        m_sampleIndices[lane] = choice;
        m_sampleIndicesVar.append(choice);
    }
    emit sampleIndicesChanged();
}

void DrumModel::pickRandomSamples()
{
    for (int lane = 0; lane < 7; ++lane) {
        const auto &samples = m_laneSamples[lane];
        if (samples.isEmpty()) {
            m_current[lane] = -1;
            continue;
        }
        const auto it = select_randomly(samples.begin(), samples.end(), m_rng);
        m_current[lane] = *it;
    }
    refreshSampleIndices();
    refreshOutput();
}

void DrumModel::playLane(int lane, int volume)
{
    if (lane < 0 || lane > 6) return;
    const int sample = m_current.value(lane, -1);
    if (sample < 0 || sample >= static_cast<int>(m_samples.size())) return;
    Mix_Chunk *chunk = m_samples.at(static_cast<size_t>(sample));
    if (!chunk) return;

    const double laneVolume = std::clamp(m_volumes.value(lane, 1.0), 0.0, 1.0);
    const int vol = std::clamp(qRound(laneVolume * volume), 0, 128);
    const int ch = Mix_PlayChannel(-1, chunk, 0);
    if (ch >= 0) Mix_Volume(ch, vol);

    const int step = m_currentStep;
    m_hitLane = lane;
    m_hitStep = step;
    emit hitChanged();
    QTimer::singleShot(120, this, [this, lane, step]() {
        if (m_hitLane == lane && m_hitStep == step) {
            m_hitLane = -1;
            m_hitStep = -1;
            emit hitChanged();
        }
    });
}

void DrumModel::playPad(int index)
{
    if (index >= 0 && index <= 6) playLane(index);
    else if (index == 7) playSnareDelay();
}

void DrumModel::playSnareDelay()
{
    const int sample = m_current.value(1, -1);
    if (sample < 0 || sample >= static_cast<int>(m_samples.size())) return;
    Mix_Chunk *chunk = m_samples.at(static_cast<size_t>(sample));
    if (!chunk) return;

    const int base = qRound(std::clamp(m_volumes.value(1, 1.0), 0.0, 1.0) * 128.0);
    for (int i = 0; i < 4; ++i) {
        const int vol = std::clamp(qRound(base / std::pow(2.0, i)), 0, 128);
        QTimer::singleShot(i * 90, this, [this, chunk, vol]() {
            const int ch = Mix_PlayChannel(-1, chunk, 0);
            if (ch >= 0) Mix_Volume(ch, vol);
        });
    }
    const int step = m_currentStep;
    m_hitLane = 1;
    m_hitStep = step;
    emit hitChanged();
    QTimer::singleShot(120, this, [this, step]() {
        if (m_hitLane == 1 && m_hitStep == step) {
            m_hitLane = -1;
            m_hitStep = -1;
            emit hitChanged();
        }
    });
}

void DrumModel::playBeat()
{
    const double r1 = std::uniform_real_distribution<double>(0.0, 1.0)(m_rng);
    if (m_randomSilence && r1 < 0.005) return;

    // "Random beat skip" advances the beat an extra step, shifting the
    // pattern instead of muting the beat (same as the original player).
    const double r2 = std::uniform_real_distribution<double>(0.0, 1.0)(m_rng);
    if (m_randomSkip && r2 < 0.6)
        m_currentStep = (m_currentStep + 1) % stepCount();

    if (m_randomSamples && std::uniform_real_distribution<double>(0.0, 1.0)(m_rng) < 0.01)
        pickRandomSamples();

    const int step = m_currentStep;
    auto stepChar = [this, step](int lane) -> QChar {
        const QString &pattern = m_patterns[lane];
        return step < pattern.size() ? pattern.at(step) : QChar(' ');
    };

    if (stepChar(0) == 'k') playLane(0);
    if (stepChar(0) == 'K') {
        playLane(0);
        const int kick = m_current.value(0, -1);
        if (kick >= 0 && kick < static_cast<int>(m_samples.size())) {
            Mix_Chunk *chunk = m_samples.at(static_cast<size_t>(kick));
            const int vol = std::clamp(qRound(m_volumes.value(0, 1.0) * 128.0), 0, 128);
            QTimer::singleShot(100, this, [chunk, vol]() {
                if (!chunk) return;
                const int ch = Mix_PlayChannel(-1, chunk, 0);
                if (ch >= 0) Mix_Volume(ch, vol);
            });
        }
    }
    if (stepChar(1) == 's') playLane(1);
    if (stepChar(2) == 'h') playLane(2);
    if (stepChar(3) == 'c') playLane(3);
    if (stepChar(4) == 't') playLane(4);
    if (stepChar(5) == 'r') playLane(5);
    if (stepChar(6) == 'o') playLane(6);

    m_currentStep = (m_currentStep + 1) % stepCount();
    emit currentStepChanged();
}

void DrumModel::playSaw()
{
    const double freq =
        bassFrequencies.at(std::uniform_int_distribution<size_t>(0, bassFrequencies.size() - 1)(m_rng)) * 2.0;
    const int rate = 22050;
    const int ms = 150;
    auto *wave = generateSawtoothWave(freq, rate, ms);
    const int bytes = rate * ms / 1000 * static_cast<int>(sizeof(int16_t));
    Mix_Chunk *chunk = Mix_QuickLoad_RAW(reinterpret_cast<Uint8 *>(wave), bytes);
    if (!chunk) {
        delete[] wave;
        return;
    }
    Mix_PlayChannel(-1, chunk, 0);
    QTimer::singleShot(ms + 100, this, [chunk, wave]() {
        Mix_FreeChunk(chunk);
        delete[] wave;
    });
}

void DrumModel::playKick()
{
    const int rate = 22050;
    const int ms = 200;
    auto *wave = generateKickDrum(rate, ms);
    const int bytes = rate * ms / 1000 * static_cast<int>(sizeof(int16_t));
    Mix_Chunk *chunk = Mix_QuickLoad_RAW(reinterpret_cast<Uint8 *>(wave), bytes);
    if (!chunk) {
        delete[] wave;
        return;
    }
    Mix_PlayChannel(-1, chunk, 0);
    QTimer::singleShot(ms + 100, this, [chunk, wave]() {
        Mix_FreeChunk(chunk);
        delete[] wave;
    });

    const int step = m_currentStep;
    m_hitLane = 0;
    m_hitStep = step;
    emit hitChanged();
    QTimer::singleShot(120, this, [this, step]() {
        if (m_hitLane == 0 && m_hitStep == step) {
            m_hitLane = -1;
            m_hitStep = -1;
            emit hitChanged();
        }
    });
}

void DrumModel::pushUndo()
{
    QJsonObject obj;
    obj.insert(QStringLiteral("grid"), QJsonArray::fromStringList(patternsToList(m_patterns)));
    m_undo.append(QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
    if (m_undo.size() > 100) m_undo.removeFirst();
    m_redo.clear();
    emit historyChanged();
}

void DrumModel::restoreGrid(const QString &snapshot)
{
    const auto obj = QJsonDocument::fromJson(snapshot.toUtf8()).object();
    const auto lines = obj.value(QStringLiteral("grid")).toArray();
    if (lines.size() != 7) return;
    QStringList patterns;
    for (const auto &v : lines) {
        const QString p = v.toString();
        if (p.size() != 16) return;
        patterns.append(p);
    }
    m_patterns.clear();
    for (const auto &p : patterns) m_patterns.append(p);
    m_gridVar = gridToVariant();
    emit gridChanged();
}

void DrumModel::toggleCell(int lane, int step)
{
    if (lane < 0 || lane > 6 || step < 0 || step >= stepCount()) return;
    pushUndo();
    QString &pattern = m_patterns[lane];
    if (step >= pattern.size()) pattern = pattern.leftJustified(stepCount(), QChar(' '));
    pattern[step] = (pattern.at(step) == ' ') ? QChar(laneChars[lane]) : QChar(' ');
    commitGrid();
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
    emit historyChanged();
}

void DrumModel::randomizePattern()
{
    pushUndo();
    for (int lane = 0; lane < 7; ++lane) {
        QString &pattern = m_patterns[lane];
        for (int step = 0; step < stepCount(); ++step) {
            const double r = std::uniform_real_distribution<double>(0.0, 1.0)(m_rng);
            if (step < pattern.size())
                pattern[step] = (r < 0.12) ? QChar(laneChars[lane]) : QChar(' ');
        }
    }
    commitGrid();
}

void DrumModel::undo()
{
    if (m_undo.isEmpty()) return;
    QJsonObject obj;
    obj.insert(QStringLiteral("grid"), QJsonArray::fromStringList(patternsToList(m_patterns)));
    m_redo.append(QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
    restoreGrid(m_undo.last());
    m_undo.removeLast();
    emit historyChanged();
}

void DrumModel::redo()
{
    if (m_redo.isEmpty()) return;
    QJsonObject obj;
    obj.insert(QStringLiteral("grid"), QJsonArray::fromStringList(patternsToList(m_patterns)));
    m_undo.append(QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
    restoreGrid(m_redo.last());
    m_redo.removeLast();
    emit historyChanged();
}

QStringList DrumModel::listPresets()
{
    QStringList names;
    const QDir dir(m_configPath + "/presets");
    if (dir.exists()) {
        for (const auto &entry : dir.entryList({"*.json"}, QDir::Files))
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
    for (int i = 0; i < 7; ++i)
        parts << QStringLiteral("%1:%2").arg(names[i]).arg(m_current.value(i, -1));
    m_output = parts.join(QStringLiteral("  "));
    emit outputChanged();
}

QJsonObject DrumModel::toJson() const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("grid"), QJsonArray::fromStringList(patternsToList(m_patterns)));
    obj.insert(QStringLiteral("bpm"), m_bpm);
    obj.insert(QStringLiteral("randomSkip"), m_randomSkip);
    obj.insert(QStringLiteral("randomSilence"), m_randomSilence);
    obj.insert(QStringLiteral("randomSamples"), m_randomSamples);
    QJsonArray volumes;
    for (double v : m_volumes) volumes.append(v);
    obj.insert(QStringLiteral("volumes"), volumes);
    QJsonArray samples;
    for (int v : m_sampleIndices) samples.append(v);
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
            for (const auto &p : patterns) m_patterns.append(p);
            m_gridVar = gridToVariant();
            gridChangedNow = true;
        }
    }

    if (obj.contains(QStringLiteral("bpm")))
        m_bpm = std::clamp(obj.value(QStringLiteral("bpm")).toDouble(m_bpm), 20.0, 1000.0);
    if (obj.contains(QStringLiteral("randomSkip")))
        m_randomSkip = obj.value(QStringLiteral("randomSkip")).toBool(m_randomSkip);
    if (obj.contains(QStringLiteral("randomSilence")))
        m_randomSilence = obj.value(QStringLiteral("randomSilence")).toBool(m_randomSilence);
    if (obj.contains(QStringLiteral("randomSamples")))
        m_randomSamples = obj.value(QStringLiteral("randomSamples")).toBool(m_randomSamples);

    if (obj.contains(QStringLiteral("volumes"))) {
        const QJsonArray arr = obj.value(QStringLiteral("volumes")).toArray();
        if (arr.size() == 7) {
            m_volumes.clear();
            m_volumesVar.clear();
            for (const auto &v : arr) {
                const double clamped = std::clamp(v.toDouble(1.0), 0.0, 1.0);
                m_volumes.append(clamped);
                m_volumesVar.append(clamped);
            }
            emit volumesChanged();
        }
    }

    if (obj.contains(QStringLiteral("samples"))) {
        const QJsonArray arr = obj.value(QStringLiteral("samples")).toArray();
        if (arr.size() == 7) {
            for (int lane = 0; lane < 7; ++lane) {
                const int choice = arr.at(lane).toInt(-1);
                if (choice >= 0 && choice < m_laneSamples[lane].size())
                    m_current[lane] = m_laneSamples[lane].at(choice);
                else
                    m_current[lane] = -1;
            }
        }
    }

    m_beatTimer.setInterval(qMax(1, qRound(60000.0 / m_bpm)));
    if (gridChangedNow) emit gridChanged();
    emit bpmChanged();
    emit randomChanged();
    refreshSampleIndices();
    refreshOutput();
}

void DrumModel::setBpm(double value)
{
    value = std::clamp(value, 20.0, 1000.0);
    if (qFuzzyCompare(m_bpm, value)) return;
    m_bpm = value;
    m_beatTimer.setInterval(qMax(1, qRound(60000.0 / m_bpm)));
    emit bpmChanged();
}

void DrumModel::setPlaying(bool value)
{
    if (m_playing == value) return;
    m_playing = value;
    if (value) m_beatTimer.start(); else m_beatTimer.stop();
    emit playingChanged();
}

void DrumModel::setRandomSkip(bool value)
{
    if (m_randomSkip == value) return;
    m_randomSkip = value;
    emit randomChanged();
}

void DrumModel::setRandomSilence(bool value)
{
    if (m_randomSilence == value) return;
    m_randomSilence = value;
    emit randomChanged();
}

void DrumModel::setRandomSamples(bool value)
{
    if (m_randomSamples == value) return;
    m_randomSamples = value;
    emit randomChanged();
}

void DrumModel::setGrid(const QVariantList &grid)
{
    if (grid.size() != 7) return;
    QStringList patterns;
    for (int lane = 0; lane < 7; ++lane) {
        const auto steps = grid[lane].toList();
        if (steps.size() != stepCount()) return;
        QString pattern;
        for (const auto &step : steps) {
            QChar ch = QChar(' ');
            switch (step.userType()) {
            case QMetaType::Bool:
                ch = step.toBool() ? QChar(laneChars[lane]) : QChar(' ');
                break;
            case QMetaType::Int:
                ch = step.toInt() != 0 ? QChar(laneChars[lane]) : QChar(' ');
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
        patterns.append(pattern);
    }
    m_patterns.clear();
    for (const auto &p : patterns) m_patterns.append(p);
    m_gridVar = gridToVariant();
    emit gridChanged();
}

void DrumModel::setVolumes(const QVariantList &volumes)
{
    if (volumes.size() != 7) return;
    m_volumes.clear();
    m_volumesVar.clear();
    for (const auto &v : volumes) {
        const double clamped = std::clamp(v.toDouble(), 0.0, 1.0);
        m_volumes.append(clamped);
        m_volumesVar.append(clamped);
    }
    emit volumesChanged();
}

void DrumModel::setSampleIndices(const QVariantList &indices)
{
    if (indices.size() != 7) return;
    for (int i = 0; i < 7; ++i) {
        const int choice = indices[i].toInt();
        if (choice >= 0 && choice < m_laneSamples[i].size())
            m_current[i] = m_laneSamples[i].at(choice);
        else
            m_current[i] = -1;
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

void DrumModel::togglePlay() { setPlaying(!m_playing); }

void DrumModel::randomizeSamples() { pickRandomSamples(); }

void DrumModel::fixSamples()
{
    setRandomSamples(false);
    setRandomSkip(true);
    setRandomSilence(true);
    setPlaying(true);
    setStatus(QStringLiteral("Samples fixed"));
}

void DrumModel::setVolume(int lane, double volume)
{
    if (lane < 0 || lane > 6) return;
    const double v = std::clamp(volume, 0.0, 1.0);
    if (std::abs(m_volumes.value(lane) - v) < 1e-9) return;
    m_volumes[lane] = v;
    if (m_volumesVar.size() != 7) {
        m_volumesVar.clear();
        for (double val : m_volumes) m_volumesVar.append(val);
    } else {
        m_volumesVar[lane] = v;
    }
    emit volumesChanged();
}

void DrumModel::setSample(int lane, int index)
{
    if (lane < 0 || lane > 6) return;
    if (index < 0 || index >= m_laneSamples[lane].size()) return;
    const int sample = m_laneSamples[lane].at(index);
    if (sample < 0) return;
    m_current[lane] = sample;
    refreshSampleIndices();
    refreshOutput();
}

void DrumModel::setCurrentStep(int step)
{
    if (stepCount() <= 0) return;
    step = ((step % stepCount()) + stepCount()) % stepCount();
    if (step == m_currentStep) return;
    m_currentStep = step;
    emit currentStepChanged();
}

void DrumModel::clearGrid()
{
    pushUndo();
    for (auto &p : m_patterns) p = QString(stepCount(), QChar(' '));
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
    commitGrid();
}

void DrumModel::setStatus(const QString &status)
{
    m_status = status;
    emit statusChanged();
}

void DrumModel::loadSettings()
{
    QSettings settings(m_configPath + "/settings.ini", QSettings::IniFormat);
    if (settings.contains(QStringLiteral("grid"))) {
        const QStringList lines = settings.value(QStringLiteral("grid")).toStringList();
        if (validPatterns(lines)) {
            m_patterns.clear();
            for (const auto &p : lines) m_patterns.append(p);
            m_gridVar = gridToVariant();
            emit gridChanged();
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
    settings.setValue(QStringLiteral("grid"), patternsToList(m_patterns));
    settings.setValue(QStringLiteral("bpm"), m_bpm);
    settings.setValue(QStringLiteral("randomSkip"), m_randomSkip);
    settings.setValue(QStringLiteral("randomSilence"), m_randomSilence);
    settings.setValue(QStringLiteral("randomSamples"), m_randomSamples);
    QVariantList volumes;
    for (double v : m_volumes) volumes.append(v);
    settings.setValue(QStringLiteral("volumes"), volumes);
    QVariantList samples;
    for (int v : m_sampleIndices) samples.append(v);
    settings.setValue(QStringLiteral("samples"), samples);
    settings.sync();
}
