#include "drummodel.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSettings>
#include <QRandomGenerator>
#include <QStandardPaths>


#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>

namespace {

constexpr int kLanes = 7;
constexpr int kSteps = 16;
constexpr double kDefaultSkipAmount = 0.6;
constexpr double kDefaultSilenceAmount = 0.005;
constexpr double kDefaultSamplesAmount = 0.01;
const char laneChars[kLanes] = {'k', 's', 'h', 'c', 't', 'r', 'o'};

QString resolveSharedPath()
{
    char buf[512];
    if (ad_shared_default_path(buf, sizeof(buf)) != 0) return {};
    return QString::fromLocal8Bit(buf);
}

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
    {"House - Four on the Floor", 124.0, 0.0, 0.04, 0.005, 0.01,
     {"k   k   k   k   ",
      "    S       S   ",
      "                ",
      "c               ",
      "                ",
      "                ",
      "  o   o   o   o "}},
    {"House - Deep", 122.0, 0.12, 0.06, 0.005, 0.01,
     {"k   k   k   k k ",
      "    S       S  s",
      " h h h h h h h h",
      "                ",
      "                ",
      "              r ",
      "  o             "}},
    {"Techno - Peak Time", 132.0, 0.0, 0.03, 0.005, 0.01,
     {"k   k   k   k   ",
      "    S       S   ",
      "HhHhHhHhHhHhHhHh",
      "c               ",
      "                ",
      "                ",
      "  o   o   o   o "}},
    {"Techno - Minimal Dub", 126.0, 0.04, 0.15, 0.02, 0.02,
     {"k     k   k     ",
      "    s       S   ",
      "  h   h   h   h ",
      "                ",
      "                ",
      "                ",
      "        o       "}},
    {"Electro - Breakbeat", 128.0, 0.05, 0.05, 0.005, 0.01,
     {"k  k    k  k    ",
      "    S       S   ",
      "HhHhHhHhHhHhHhHh",
      "c               ",
      "              tt",
      "                ",
      "      o       o "}},
    {"Breakbeat - Big Beat", 136.0, 0.08, 0.05, 0.01, 0.01,
     {"k  k  k   k  k  ",
      "    S  s    S  s",
      "h h h h h h h h ",
      "c               ",
      "             t  ",
      "                ",
      "           o    "}},
    {"Jungle - Amen Roll", 170.0, 0.0, 0.06, 0.005, 0.01,
     {"k  k    k k     ",
      "  s S  s   s S  ",
      "HhHhHhHhHhHhHhHh",
      "                ",
      "              tt",
      "                ",
      "            o   "}},
    {"Dubstep - Half-Time", 140.0, 0.02, 0.05, 0.005, 0.01,
     {"k     k   k     ",
      "        S       ",
      "h h h h h h h h ",
      "                ",
      "                ",
      "                ",
      "            o   "}},
    {"Funk - Ghost Notes", 104.0, 0.16, 0.08, 0.01, 0.01,
     {"k    k  k   k  k",
      "    S  s    S Ss",
      "H h h H h h H h ",
      "c               ",
      "                ",
      "                ",
      "          o     "}},
    {"Soul - Motown", 112.0, 0.08, 0.05, 0.005, 0.01,
     {"k   k  k    k  k",
      "    S       S   ",
      "h h h h h h h h ",
      "c               ",
      "                ",
      "                ",
      "                "}},
    {"Afrobeat", 108.0, 0.10, 0.06, 0.005, 0.01,
     {"k     k   k     ",
      "  S s   S s   S ",
      "h h h h h h h h ",
      "                ",
      "        t     t ",
      "                ",
      "      o         "}},
    {"Reggae - One Drop", 80.0, 0.10, 0.05, 0.01, 0.01,
     {"        k       ",
      "    s   S   s   ",
      "  h   h   h   h ",
      "                ",
      "                ",
      "                ",
      "                "}},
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

DrumModel::DrumModel(const QString &ctlPath, QObject *parent)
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

    // The plugin's skip/silence RNG seed: chosen once, kept across every
    // params rewrite so a window session does not re-seed the sequencer
    // on each edit.
    m_seed = QRandomGenerator::global()->generate() | 1u;

    const QByteArray envCtl = qgetenv("AUTODRUMS_CTL");
    if (!ctlPath.isEmpty()) m_ctlPath = ctlPath;
    else if (!envCtl.isEmpty()) m_ctlPath = QString::fromLocal8Bit(envCtl);
    else m_ctlPath = QStringLiteral("autodrums-ctl");
    // Rack tools (tests may override both).
    {
        const QString rackBin = qEnvironmentVariable("AUTODRUMS_RACK_BIN");
        m_rackBinPath = rackBin.isEmpty() ? QStringLiteral("hururack") : rackBin;
        const QString rackCtl = qEnvironmentVariable("AUTODRUMS_RACK_CTL");
        m_rackCtlPath = rackCtl.isEmpty() ? QStringLiteral("hururack-ctl") : rackCtl;
    }

    // XDG_CONFIG_HOME directly (like the sibling windows' state dirs):
    // QStandardPaths caches ConfigLocation after the first call, which would
    // leak one test's settings.ini into the next sandbox.
    {
        const QByteArray cfgEnv = qgetenv("XDG_CONFIG_HOME");
        const QString cfgBase = cfgEnv.isEmpty()
            ? QStandardPaths::writableLocation(QStandardPaths::ConfigLocation)
            : QString::fromLocal8Bit(cfgEnv);
        m_configPath = cfgBase + "/autodrums";
    }
    QDir().mkpath(m_configPath);
    m_presets = listPresets();

    loadSamples();
    loadSettings();

    m_sharedPath = resolveSharedPath();
    if (!m_sharedPath.isEmpty())
        m_shared = ad_shared_open(m_sharedPath.toLocal8Bit().constData(), 1);
    commitParams();

    m_meterPoll.setInterval(33);
    connect(&m_meterPoll, &QTimer::timeout, this, &DrumModel::pollMeters);
    m_meterPoll.start();

    m_chainPoll.setInterval(3000);
    connect(&m_chainPoll, &QTimer::timeout, this, &DrumModel::refreshChain);
    m_chainPoll.start();
    QTimer::singleShot(0, this, &DrumModel::refreshChain);
    refreshDevices();
}


DrumModel::~DrumModel()
{
    m_meterPoll.stop();
    m_chainPoll.stop();
    if (m_devProc) { m_devProc->disconnect(this); m_devProc->kill(); m_devProc->waitForFinished(200); }
    if (m_ctlProc) { m_ctlProc->kill(); m_ctlProc->waitForFinished(200); }
    if (m_probeProc) { m_probeProc->disconnect(this); m_probeProc->kill(); m_probeProc->waitForFinished(200); }
    saveSettings();
    if (m_shared) {
        ad_shared_close(m_shared);
        m_shared = nullptr;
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

bool DrumModel::loadSamples(const QStringList &preserveNames)
{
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
    for (int lane = 0; lane < kLanes; ++lane) ++m_epoch[lane];
    commitParams();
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
    commitParams();
}


void DrumModel::playPad(int index)
{
    if (index < 0 || index > 7) return;
    if (m_shared) {
        const AdEvent event{AD_EV_PAD, static_cast<uint32_t>(index), 0};
        ad_shared_push_event(m_shared, &event);
    }
    setHits(1 << (index == 7 ? 1 : index), m_currentStep);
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




void DrumModel::playSaw()
{
    const double freq =
        bassFrequencies.at(std::uniform_int_distribution<size_t>(0, bassFrequencies.size() - 1)(m_rng)) * 4.0;
    if (!m_shared) return;
    const AdEvent event{AD_EV_SAW, static_cast<uint32_t>(freq), 0};
    ad_shared_push_event(m_shared, &event);
}

void DrumModel::playKick()
{
    if (m_shared) {
        const AdEvent event{AD_EV_KICK, 0, 0};
        ad_shared_push_event(m_shared, &event);
    }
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
    commitParams();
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
    commitParams();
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

QStringList bundledPresetDirs()
{
    // Where installed-from-source / installed presets live when the window is
    // run from a checkout (the repo presets/ dir) or from build/ next to it.
    // Installed copies live in ~/.config/autodrums/presets and are scanned
    // first by listPresets()/findPresetFile().
    QStringList dirs;
    dirs << QStringLiteral("presets");
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) dirs << appDir + QStringLiteral("/../presets");
    return dirs;
}

QString presetNameValid(const QString &name)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || trimmed == QStringLiteral(".") ||
        trimmed == QStringLiteral("..") || trimmed.contains('/') ||
        trimmed.contains('\\'))
        return {};
    return trimmed;
}

QString findPresetFile(const QString &configPath, const QString &name)
{
    const QString cfg = configPath + QStringLiteral("/presets/") + name +
                        QStringLiteral(".json");
    if (QFile::exists(cfg)) return cfg;
    for (const QString &dir : bundledPresetDirs()) {
        const QString cand = dir + '/' + name + QStringLiteral(".json");
        if (QFile::exists(cand)) return cand;
    }
    return {};
}

QStringList DrumModel::listPresets()
{
    QStringList names;
    auto scan = [&names](const QString &path) {
        const QDir dir(path);
        if (!dir.exists()) return;
        for (const auto &entry : dir.entryList({QStringLiteral("*.json")}, QDir::Files))
            names.append(QFileInfo(entry).completeBaseName());
    };
    scan(m_configPath + "/presets");
    for (const QString &dir : bundledPresetDirs()) scan(dir);
    names.removeDuplicates();
    names.sort();
    return names;
}

QString DrumModel::presetPath(const QString &name) const
{
    // Where savePreset() writes: always the user's config dir (a saved preset
    // shadows a bundled one of the same name).
    const QString trimmed = presetNameValid(name);
    if (trimmed.isEmpty()) return {};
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
    const QString trimmed = presetNameValid(name);
    if (trimmed.isEmpty()) {
        setStatus(QStringLiteral("Invalid preset name"));
        return;
    }
    const QString path = findPresetFile(m_configPath, trimmed);
    if (path.isEmpty()) {
        setStatus(QStringLiteral("Preset not found: %1").arg(trimmed));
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
    commitParams();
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
    const QString trimmed = presetNameValid(name);
    if (trimmed.isEmpty()) {
        setStatus(QStringLiteral("Invalid preset name"));
        return;
    }
    const QString path = presetPath(trimmed);
    if (!QFile::exists(path)) {
        // A bundled preset (repo presets/ or the copy install put in the
        // config dir is a plain file and is deleted above); a repo-bundled
        // one cannot be deleted from the window.
        if (!findPresetFile(m_configPath, trimmed).isEmpty())
            setStatus(QStringLiteral("Built-in preset %1 cannot be deleted").arg(trimmed));
        else
            setStatus(QStringLiteral("Preset not found: %1").arg(trimmed));
        return;
    }
    if (!QFile::remove(path)) {
        setStatus(QStringLiteral("Preset not found: %1").arg(trimmed));
        return;
    }
    if (m_preset == trimmed) {
        m_preset.clear();
        emit presetChanged();
    }
    setStatus(QStringLiteral("Deleted preset %1").arg(trimmed));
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
    commitParams();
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
    commitParams();
}

void DrumModel::setSwing(double value)
{
    value = std::clamp(value, 0.0, 0.5);
    if (fuzzyEq(m_swing, value)) return;
    m_swing = value;
    emit swingChanged();
    commitParams();
}

void DrumModel::setPlaying(bool value)
{
    if (m_playing == value) return;
    m_playing = value;
    emit playingChanged();
    commitParams();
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
    commitParams();
}

void DrumModel::setSilenceAmount(double value)
{
    value = std::clamp(value, 0.0, 1.0);
    if (fuzzyEq(m_silenceAmount, value)) return;
    m_silenceAmount = value;
    emit randomChanged();
    commitParams();
}

void DrumModel::setSamplesAmount(double value)
{
    value = std::clamp(value, 0.0, 1.0);
    if (fuzzyEq(m_samplesAmount, value)) return;
    m_samplesAmount = value;
    emit randomChanged();
    commitParams();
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
    commitParams();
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
    commitParams();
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
    commitParams();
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
    commitParams();
}

void DrumModel::setSample(int lane, int index)
{
    if (lane < 0 || lane >= kLanes) return;
    if (index < 0 || index >= static_cast<int>(m_lanes[lane].size())) return;
    m_currentIdx[lane] = index;
    refreshSampleIndices();
    refreshOutput();
    commitParams();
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

void DrumModel::commitParams()
{
    if (!m_shared) return;
    AdParams p;
    std::memset(&p, 0, sizeof(p));
    p.bpm = m_bpm;
    p.swing = m_swing;
    p.skip_amount = static_cast<float>(m_skipAmount);
    p.silence_amount = static_cast<float>(m_silenceAmount);
    p.samples_amount = static_cast<float>(m_samplesAmount);
    for (int lane = 0; lane < kLanes; ++lane)
        p.lane_vol[lane] = static_cast<float>(std::clamp(m_volumes.value(lane, 1.0), 0.0, 1.0));
    p.master = 1.0f;
    p.ceiling = -1.0f;
    p.playing = m_playing ? 1 : 0;
    p.seed = m_seed;
    for (int lane = 0; lane < kLanes; ++lane) {
        const QString pattern = sanitizePattern(m_patterns.value(lane), lane);
        for (int step = 0; step < kSteps; ++step)
            p.grid[lane][step] = pattern.at(step).toLatin1();
        QString path;
        const int idx = m_currentIdx[lane];
        if (idx >= 0 && idx < static_cast<int>(m_lanes[lane].size())) {
            const Sample &sample = m_lanes[lane][static_cast<size_t>(idx)];
            if (!sample.synth && QFileInfo(sample.absPath).isFile())
                path = sample.absPath;
        }
        // A changed selection bumps the lane's reload epoch so the plugin
        // reloads that lane's file; an unchanged path keeps its epoch.
        if (path != m_lastPath[lane]) {
            ++m_epoch[lane];
            m_lastPath[lane] = path;
        }
        p.reload_epoch[lane] = m_epoch[lane];
        const QByteArray bytes = path.toLocal8Bit();
        std::strncpy(p.sample_path[lane], bytes.constData(), AD_PATH_MAX - 1);
        p.sample_path[lane][AD_PATH_MAX - 1] = '\0';
    }
    ad_shared_write_params(m_shared, &p);
}

void DrumModel::pollMeters()
{
    if (m_demo) return;
    if (!m_shared) return;
    bool metersDirty = false;
    const bool running = m_shared->running != 0;
    if (running != m_running) { m_running = running; metersDirty = true; }
    if (m_shared->in_level_db != m_levelIn) { m_levelIn = m_shared->in_level_db; metersDirty = true; }
    if (m_shared->out_level_db != m_levelOut) { m_levelOut = m_shared->out_level_db; metersDirty = true; }
    if (m_shared->voices != m_voices) { m_voices = m_shared->voices; metersDirty = true; }
    {
        const bool cl = m_shared->clock_linked != 0;
        const bool cp = m_shared->clock_playing != 0;
        const double cb = m_shared->clock_bpm;
        const double cs = m_shared->clock_swing;
        if (cl != m_clockLinked || cp != m_clockPlaying || cb != m_clockBpm ||
            cs != m_clockSwing) {
            m_clockLinked = cl;
            m_clockPlaying = cp;
            m_clockBpm = cb;
            m_clockSwing = cs;
            metersDirty = true;
        }
    }
    if (metersDirty) emit metersChanged();

    const unsigned int serial = m_shared->step_serial;
    if (serial == m_lastSerial) return;
    m_lastSerial = serial;
    m_currentStep = static_cast<int>(m_shared->current_step % kSteps);
    emit currentStepChanged();
    // GUI-owned sample swapping: the window owns the library, so on a step
    // tick it may re-pick every lane's sample (commitParams then bumps the
    // reload epochs). The plugin ignores samples_amount itself.
    if (m_playing && m_samplesAmount > 0.0 && roll() < m_samplesAmount)
        pickRandomSamples();
    setHits(static_cast<int>(m_shared->hit_mask), m_currentStep);
}

void DrumModel::demoSeed()
{
    m_demo = true;
    m_running = true;
    m_levelIn = -14.2;
    m_levelOut = -16.8;
    seedDemoDevices();
    emit metersChanged();
}

// ---- chain control (autodrums-ctl asynchronously, like the other windows) ----

void DrumModel::refreshChain()
{
    if (m_demo || m_chainBusy || m_probeProc) return;
    // Rack membership first, so the pickers can lock while autodrums is a
    // hururack slot. rc 0 with a slot number = racked; anything else (label
    // absent, hururack not installed) = standalone. The status read below
    // then follows the matching ctl, exactly as the toggles do.
    auto *probe = new QProcess(this);
    m_probeProc = probe;
    connect(probe, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, probe](int rc, QProcess::ExitStatus status) {
                bool racked = false;
                int slot = -1;
                if (status == QProcess::NormalExit && rc == 0) {
                    bool ok = false;
                    const int v = QString::fromLocal8Bit(probe->readAllStandardOutput()).trimmed().toInt(&ok);
                    if (ok && v >= 0) { racked = true; slot = v; }
                }
                if (m_probeProc == probe) m_probeProc = nullptr;
                probe->deleteLater();
                if (racked != m_racked || slot != m_rackSlot) {
                    m_racked = racked;
                    m_rackSlot = slot;
                    emit chainChanged();
                }
                refreshChainStatus();
            });
    connect(probe, &QProcess::errorOccurred, this, [this, probe](QProcess::ProcessError) {
        if (m_probeProc == probe) m_probeProc = nullptr;
        probe->deleteLater();
        const bool was = m_racked;
        m_racked = false;
        m_rackSlot = -1;
        if (was) emit chainChanged();
        refreshChainStatus();
    });
    probe->start(m_rackBinPath, {QStringLiteral("--slot-of"), QStringLiteral("autodrums")});
}

QString DrumModel::activeCtlPath() const
{
    return m_racked ? m_rackCtlPath : m_ctlPath;
}

void DrumModel::refreshChainStatus()
{
    if (m_chainBusy) return;
    auto *proc = new QProcess(this);
    proc->start(activeCtlPath(), {QStringLiteral("status")});
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, proc](int, QProcess::ExitStatus) {
                const QString out = QString::fromLocal8Bit(proc->readAllStandardOutput());
                bool on = false;
                bool byp = false;
                QString inp;
                QString tgt;
                for (const QString &line : out.split('\n')) {
                    if (line.startsWith(QLatin1String("conf:")) &&
                        !line.contains(QLatin1String("(none)")))
                        on = true;
                    if (line.startsWith(QLatin1String("bypassed:")))
                        byp = line.contains(QLatin1String("yes"));
                    if (line.startsWith(QLatin1String("input:")))
                        inp = line.mid(6).trimmed();
                    if (line.startsWith(QLatin1String("target:")))
                        tgt = line.mid(7).trimmed();
                }
                if (on != m_chainOn) {
                    m_chainOn = on;
                    emit chainChanged();
                }
                if (m_chainBypassed != byp) { m_chainBypassed = byp; emit chainChanged(); }
                bool devChanged = false;
                if (!inp.isEmpty() && inp != QStringLiteral("(unset)") && m_inputRaw != inp) { m_inputRaw = inp; devChanged = true; }
                if (m_outputRaw != tgt) { m_outputRaw = tgt; devChanged = true; }
                if (devChanged) emit devicesChanged();

                proc->deleteLater();
            });
    connect(proc, &QProcess::errorOccurred, this, [proc]() { proc->deleteLater(); });
}


// Generic ctl action (bypass/use/input/output): same async pattern and
// status reporting as toggleChain, with the action's arguments appended.
void DrumModel::runCtlAction(const QString &action, const QStringList &args, const QString &busyText)
{
    if (m_chainBusy) return;
    const QString prog = activeCtlPath();
    m_chainBusy = true;
    emit chainChanged();
    setStatus(busyText);
    QProcess *p = new QProcess(this);
    m_ctlProc = p;
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError) {
        if (m_ctlProc == p) m_ctlProc = nullptr;
        m_chainBusy = false;
        emit chainChanged();
        setStatus(QStringLiteral("%1 is not available (install it with 'make install')").arg(p->program()));
        p->deleteLater();
    });
    connect(p, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this, p, action](int rc, QProcess::ExitStatus) {
        const QString out = QString::fromLocal8Bit(p->readAllStandardOutput());
        const QString err = QString::fromLocal8Bit(p->readAllStandardError()).trimmed();
        const QStringList lines = out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        const QString last = lines.isEmpty() ? QString() : lines.last().trimmed();
        if (m_ctlProc != p) { p->deleteLater(); return; }
        m_ctlProc = nullptr;
        m_chainBusy = false;
        if (rc == 0 && action == QLatin1String("bypass")) m_chainBypassed = true;
        else if (rc == 0 && action == QLatin1String("use")) m_chainBypassed = false;
        emit chainChanged();
        if (rc != 0)
            setStatus(err.isEmpty() ? QStringLiteral("%1 %2 failed (rc %3)").arg(p->program(), action).arg(rc)
                                    : err);
        else
            setStatus(last.isEmpty() ? QStringLiteral("chain %1").arg(action) : last);
        p->deleteLater();
        QTimer::singleShot(1200, this, &DrumModel::refreshChain);
    });
    p->start(prog, QStringList{action} + args);
}

// True chain bypass (routing/mute, never a restart). Distinct from any
// DSP-level bypass the plugin itself may have.
void DrumModel::toggleChainBypass()
{
    if (m_chainBusy || !m_chainOn) return;
    if (m_chainBypassed)
        runCtlAction(QStringLiteral("use"), {},
                     QStringLiteral("routing audio back through the chain…"));
    else
        runCtlAction(QStringLiteral("bypass"), {},
                     QStringLiteral("bypassing the chain — audio goes straight to hardware, no restart…"));
}

// Input/output selection (like the other windows' pickers). Selections are
// applied optimistically; the status poll corrects them if the ctl command
// failed. Applying one restarts PipeWire — the busy text says so.
void DrumModel::setInputIndex(int index)
{
    // Only an in-flight ctl command blocks the choice: gating on m_ctlProc
    // too meant any selection that landed while the 3 s status poll owned it
    // was dropped (the ComboBox had already moved, so it silently reverted).
    if (m_chainBusy) return;
    if (index < 0 || index >= m_inputRaws.size()) return;
    const QString raw = m_inputRaws.value(index);
    if (raw == m_inputRaw) return;
    m_inputRaw = raw;
    emit devicesChanged();
    runCtlAction(QStringLiteral("input"), QStringList{raw},
                 QStringLiteral("switching chain input — PipeWire restarts, audio drops ~2 s…"));
}

void DrumModel::setOutputIndex(int index)
{
    if (m_chainBusy) return;
    if (index < 0 || index >= m_outputRaws.size()) return;
    const QString raw = m_outputRaws.value(index);
    if (raw == m_outputRaw) return;
    m_outputRaw = raw;
    emit devicesChanged();
    runCtlAction(QStringLiteral("output"), QStringList{raw},
                 QStringLiteral("switching chain output — PipeWire restarts, audio drops ~2 s…"));
}

void DrumModel::refreshDevices()
{
    if (m_devProc) return;
    if (m_demo) {  // a demo render must not depend on this machine's session
        seedDemoDevices();
        return;
    }
    startDeviceFetch(true);
}

void DrumModel::startDeviceFetch(bool sources)
{
    const QString prog = m_ctlPath;
    QProcess *p = new QProcess(this);
    m_devProc = p;
    connect(p, &QProcess::errorOccurred, this, [this, p, sources](QProcess::ProcessError) {
        if (m_devProc == p) m_devProc = nullptr;
        p->deleteLater();
        if (sources) startDeviceFetch(false);
    });
    connect(p, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this, p, sources](int rc, QProcess::ExitStatus) {
        if (m_devProc != p) { p->deleteLater(); return; }
        m_devProc = nullptr;
        if (rc == 0)
            parseDevices(sources, QString::fromLocal8Bit(p->readAllStandardOutput()));
        p->deleteLater();
        if (sources) startDeviceFetch(false);
    });
    p->start(prog, QStringList{sources ? QStringLiteral("sources") : QStringLiteral("sinks")});
}

// The ctl's sources/sinks output is "name<TAB>description" per line.
void DrumModel::parseDevices(bool sources, const QString &out)
{
    QStringList raws;
    QStringList labels;
    if (sources) {
        raws << QStringLiteral("system");
        labels << QStringLiteral("System audio (autodrums.sink)");
    }
    const QStringList lines = out.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QStringList parts = line.split(QLatin1Char('\t'));
        if (parts.isEmpty()) continue;
        const QString name = parts.value(0).trimmed();
        if (name.isEmpty()) continue;
        const QString desc = parts.value(1).trimmed();
        raws << name;
        labels << (desc.isEmpty() ? name : desc);
    }
    // Keep a selection that is no longer listed (unplugged mic, renamed sink)
    // in the list, marked, instead of silently falling back to entry 0 —
    // otherwise the picker claims "System audio" while the chain still taps
    // the missing device.
    if (sources) {
        if (!raws.contains(m_inputRaw)) {
            raws << m_inputRaw;
            labels << m_inputRaw + QStringLiteral(" (not present)");
        }
        m_inputLabels = labels;
        m_inputRaws = raws;
    } else {
        if (!m_outputRaw.isEmpty() && !raws.contains(m_outputRaw)) {
            raws << m_outputRaw;
            labels << m_outputRaw + QStringLiteral(" (not present)");
        }
        m_outputRaws = raws;
        m_outputLabels = labels;
    }
    emit devicesChanged();
}

// Placeholder in/out entries for --demo: the pickers are part of the window,
// so an offscreen render should show them filled without asking the host's
// PipeWire session for anything.
void DrumModel::seedDemoDevices()
{
    m_inputRaws = { QStringLiteral("system"),
                    QStringLiteral("alsa_input.pci-0000_00_1f.3.analog-stereo"),
                    QStringLiteral("alsa_output.pci-0000_00_1f.3.analog-stereo.monitor") };
    m_inputLabels = { QStringLiteral("System audio (autodrums.sink)"),
                      QStringLiteral("Built-in Microphone"),
                      QStringLiteral("Monitor of Built-in Speakers") };
    m_outputRaws = { QStringLiteral("alsa_output.pci-0000_00_1f.3.analog-stereo") };
    m_outputLabels = { QStringLiteral("Built-in Speakers") };
    m_inputRaw = QStringLiteral("system");
    m_outputRaw = m_outputRaws.value(0);
    emit devicesChanged();
}

void DrumModel::toggleChain()
{
    if (m_chainBusy) return;
    m_chainBusy = true;
    emit chainChanged();
    setStatus(m_chainOn ? QStringLiteral("disabling the autodrums chain — PipeWire restarts, audio drops ~2 s…")
                        : QStringLiteral("enabling the autodrums chain — PipeWire restarts, audio drops ~2 s…"));
    m_ctlProc = new QProcess(this);
    // While racked this button drives the rack chain (hururack-ctl), as
    // the sibling windows do; standalone it drives our own chain.
    m_ctlProc->start(activeCtlPath(), {m_chainOn ? QStringLiteral("off") : QStringLiteral("on")});
    connect(m_ctlProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus st) {
                QProcess *proc = m_ctlProc;
                m_ctlProc = nullptr;
                const QString out = QString::fromLocal8Bit(proc->readAllStandardOutput() + proc->readAllStandardError());
                m_chainBusy = false;
                if (st != QProcess::NormalExit || code != 0)
                    setStatus(QStringLiteral("ctl failed: ") + out.trimmed().split('\n').last());
                else
                    setStatus(out.trimmed().split('\n').last());
                if (proc) proc->deleteLater();
                emit chainChanged();
                QTimer::singleShot(1200, this, &DrumModel::refreshChain);
            });
    connect(m_ctlProc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart) return;
        QProcess *proc = m_ctlProc;
        m_ctlProc = nullptr;
        m_chainBusy = false;
        if (proc) proc->deleteLater();
        setStatus(QStringLiteral("could not run %1").arg(activeCtlPath()));
        emit chainChanged();
    });
}
