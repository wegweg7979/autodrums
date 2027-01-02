// Model tests for autodrums-gui: the sample classifier, the fixture-library
// model, scalar clamps, grid editing, presets/styles, the shared-mmap hand-off
// to the plugin, pad-event ring pushes, step polling, and the chain toggle
// against a fake ctl. Every test runs in a temp XDG sandbox with a fixture
// sample library, so no real session, settings or samples are touched.
#include <QtTest>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTextStream>

#include <cmath>

#include "drummodel.h"
#include "autodrums_shared.h"

static QString writeScript(const QString &dir, const QString &name, const QString &body)
{
    const QString path = dir + '/' + name;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return {};
    QTextStream(&f) << body;
    f.close();
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner |
                                  QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther);
    return path;
}

static bool near(double a, double b) { return std::abs(a - b) < 1e-9; }

int laneOptionCount(const DrumModel &model, int lane)
{
    return model.sampleOptions().value(lane).toList().size();
}

QString currentSampleRelPath(const DrumModel &model, int lane)
{
    const int idx = model.sampleIndices().value(lane).toInt();
    if (idx < 0) return {};
    return model.sampleOptions().value(lane).toList().value(idx).toString();
}

// Minimal valid PCM WAV (silence), 16-bit mono.
static bool writeWav(const QString &path)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    const int rate = 22050;
    const int frames = rate / 10;
    const uint32_t dataBytes = static_cast<uint32_t>(frames) * 2;
    auto put32 = [&file](uint32_t v) {
        for (int i = 0; i < 4; ++i) file.putChar(static_cast<char>((v >> (8 * i)) & 0xff));
    };
    auto put16 = [&file](uint16_t v) {
        for (int i = 0; i < 2; ++i) file.putChar(static_cast<char>((v >> (8 * i)) & 0xff));
    };
    file.write("RIFF", 4);
    put32(36 + dataBytes);
    file.write("WAVEfmt ", 8);
    put32(16);
    put16(1); // PCM
    put16(1); // mono
    put32(rate);
    put32(rate * 2);
    put16(2);
    put16(16);
    file.write("data", 4);
    put32(dataBytes);
    file.write(QByteArray(static_cast<int>(dataBytes), '\0'));
    return file.size() > 44;
}

// Minimal valid IEEE-float WAV (silence), float32 mono.
static bool writeWavFloat(const QString &path)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    const int rate = 22050;
    const int frames = rate / 10;
    const uint32_t dataBytes = static_cast<uint32_t>(frames) * 4;
    auto put32 = [&file](uint32_t v) {
        for (int i = 0; i < 4; ++i) file.putChar(static_cast<char>((v >> (8 * i)) & 0xff));
    };
    auto put16 = [&file](uint16_t v) {
        for (int i = 0; i < 2; ++i) file.putChar(static_cast<char>((v >> (8 * i)) & 0xff));
    };
    file.write("RIFF", 4);
    put32(36 + dataBytes);
    file.write("WAVEfmt ", 8);
    put32(18);
    put16(3); // IEEE float
    put16(1); // mono
    put32(rate);
    put32(rate * 4);
    put16(4);
    put16(32);
    put16(0); // cbSize
    file.write("data", 4);
    put32(dataBytes);
    file.write(QByteArray(static_cast<int>(dataBytes), '\0'));
    return file.size() > 44;
}

class GuiTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void init();
    void cleanup();

    void classifier();
    void fixtureLibrary();
    void scalarClamps();
    void gridEditing();
    void modelWorkflow();
    void emptyPartialAndReload();
    void sharedHandoff();
    void padEvents();
    void stepPolling();
    void chainToggleWithFakeCtl();
    void rackedLocksRouting();

private:
    QTemporaryDir *m_tmp = nullptr;
    QTemporaryDir *m_fixtures = nullptr;
    QString m_fixtureRoot;
    QString m_oldRuntime, m_oldConfig, m_oldState, m_oldSamples, m_oldShared, m_oldCtl;
    QString m_oldRackBin, m_oldRackCtl;
};

void GuiTests::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    // Keep every test out of the real rack unless a test opts in.
    qputenv("AUTODRUMS_RACK_BIN", "/nonexistent/hururack");
    qputenv("AUTODRUMS_RACK_CTL", "/nonexistent/hururack-ctl");
    m_fixtures = new QTemporaryDir;
    QVERIFY(m_fixtures->isValid());
    m_fixtureRoot = m_fixtures->path();
    const QStringList fixtures = {
        "kick-01.wav", "MyKick-02.WAV", "kick-03.wav",
        "Acoustic snare-02.wav", "bob-SdSt-01.wav", "ElecK05-Clap01.wav",
        "CYCdh_Sab_ClHat-10.wav", "KHats Clsd-03.wav", "Acoustic Hat-04.wav",
        "Trash Crashes/TrashA-01.wav", "china-01.wav",
        "tom01.wav",
        "Ride-01.wav", "darkride-01.wav", "CYCdh_ElecK01-Cymbal.wav",
        "ophat-01.wav", "KHats Open-02.wav",
        "loop-140bpm.wav", "perc-01.wav"
    };
    for (const QString &name : fixtures) {
        // One float-format fixture: the pooler only records paths, but the
        // file on disk should be a valid WAV of either flavour.
        const bool ok = name == QStringLiteral("tom01.wav")
                            ? writeWavFloat(m_fixtureRoot + '/' + name)
                            : writeWav(m_fixtureRoot + '/' + name);
        QVERIFY2(ok, qPrintable(name));
    }
}

void GuiTests::init()
{
    m_tmp = new QTemporaryDir;
    QVERIFY(m_tmp->isValid());
    m_oldRuntime = QString::fromLocal8Bit(qgetenv("XDG_RUNTIME_DIR"));
    m_oldConfig = QString::fromLocal8Bit(qgetenv("XDG_CONFIG_HOME"));
    m_oldState = QString::fromLocal8Bit(qgetenv("XDG_STATE_HOME"));
    m_oldSamples = QString::fromLocal8Bit(qgetenv("AUTODRUMS_SAMPLES"));
    m_oldShared = QString::fromLocal8Bit(qgetenv("AUTODRUMS_SHARED"));
    m_oldCtl = QString::fromLocal8Bit(qgetenv("AUTODRUMS_CTL"));
    m_oldRackBin = QString::fromLocal8Bit(qgetenv("AUTODRUMS_RACK_BIN"));
    m_oldRackCtl = QString::fromLocal8Bit(qgetenv("AUTODRUMS_RACK_CTL"));
    qputenv("XDG_RUNTIME_DIR", m_tmp->path().toUtf8());
    qputenv("XDG_CONFIG_HOME", (m_tmp->path() + "/config").toUtf8());
    qputenv("XDG_STATE_HOME", (m_tmp->path() + "/state").toUtf8());
    qputenv("AUTODRUMS_SAMPLES", m_fixtureRoot.toUtf8());
    qputenv("AUTODRUMS_CTL", "/nonexistent/autodrums-ctl");
    qputenv("AUTODRUMS_RACK_BIN", "/nonexistent/hururack");
    qputenv("AUTODRUMS_RACK_CTL", "/nonexistent/hururack-ctl");
    qunsetenv("AUTODRUMS_SHARED");
}

void GuiTests::cleanup()
{
    qunsetenv("AUTODRUMS_SHARED");
    if (m_oldShared.isEmpty()) qunsetenv("AUTODRUMS_SHARED"); else qputenv("AUTODRUMS_SHARED", m_oldShared.toUtf8());
    if (m_oldRuntime.isEmpty()) qunsetenv("XDG_RUNTIME_DIR"); else qputenv("XDG_RUNTIME_DIR", m_oldRuntime.toUtf8());
    if (m_oldConfig.isEmpty()) qunsetenv("XDG_CONFIG_HOME"); else qputenv("XDG_CONFIG_HOME", m_oldConfig.toUtf8());
    if (m_oldState.isEmpty()) qunsetenv("XDG_STATE_HOME"); else qputenv("XDG_STATE_HOME", m_oldState.toUtf8());
    if (m_oldSamples.isEmpty()) qunsetenv("AUTODRUMS_SAMPLES"); else qputenv("AUTODRUMS_SAMPLES", m_oldSamples.toUtf8());
    if (m_oldCtl.isEmpty()) qunsetenv("AUTODRUMS_CTL"); else qputenv("AUTODRUMS_CTL", m_oldCtl.toUtf8());
    if (m_oldRackBin.isEmpty()) qunsetenv("AUTODRUMS_RACK_BIN"); else qputenv("AUTODRUMS_RACK_BIN", m_oldRackBin.toUtf8());
    if (m_oldRackCtl.isEmpty()) qunsetenv("AUTODRUMS_RACK_CTL"); else qputenv("AUTODRUMS_RACK_CTL", m_oldRackCtl.toUtf8());
    delete m_tmp;
    m_tmp = nullptr;
}

void GuiTests::classifier()
{
    using autodrums::laneForSamplePath;
    QCOMPARE(laneForSamplePath("kick-01.wav"), 0);
    QCOMPARE(laneForSamplePath("Studio/Kick Drum A.wav"), 0);
    QCOMPARE(laneForSamplePath("Acoustic snare-02.wav"), 1);
    QCOMPARE(laneForSamplePath("CYCdh_K1-SdSt-06.wav"), 1);
    QCOMPARE(laneForSamplePath("ElecK05-Clap01.wav"), 1);
    QCOMPARE(laneForSamplePath("CYCdh_Sab_ClHat-10.wav"), 2);
    QCOMPARE(laneForSamplePath("KHats Clsd-03.wav"), 2);
    QCOMPARE(laneForSamplePath("Acoustic/KHats PdHat-01.wav"), 2);
    QCOMPARE(laneForSamplePath("Acoustic Hat-04.wav"), 2);
    QCOMPARE(laneForSamplePath("CYCdh_TrashA-01.wav"), 3);
    QCOMPARE(laneForSamplePath("Kit/China-01.wav"), 3);
    QCOMPARE(laneForSamplePath("Kit13/CYCdh_K4Tom-02.wav"), 4);
    QCOMPARE(laneForSamplePath("CYCdh_ElecK01-Cymbal.wav"), 5);
    QCOMPARE(laneForSamplePath("DarkRide-01.wav"), 5);
    QCOMPARE(laneForSamplePath("CYCdh_K3OpHat-01.wav"), 6);
    QCOMPARE(laneForSamplePath("KHats Open-02.wav"), 6);
    QCOMPARE(laneForSamplePath("Kit/KHats HlfOp-01.wav"), 6);
    QCOMPARE(laneForSamplePath("Snares/LudwigA-01.wav"), 1);
    QCOMPARE(laneForSamplePath("Hi Hats/Acoustic-01.wav"), 2);
    QCOMPARE(laneForSamplePath("Cymbals/Trash-01.wav"), 3);
    QCOMPARE(laneForSamplePath("Kicks/SnareHit-01.wav"), 1);
    QCOMPARE(laneForSamplePath("Kurz/Perc-01.wav"), -1);
    QCOMPARE(laneForSamplePath("Kit/FX01.wav"), -1);

    QVERIFY(autodrums::isPlayableSampleFile("a.WAV"));
    QVERIFY(autodrums::isPlayableSampleFile("a.Ogg"));
    QVERIFY(!autodrums::isPlayableSampleFile("loop-140bpm.wav"));
    QVERIFY(!autodrums::isPlayableSampleFile("drumloop120.wav"));
    QVERIFY(!autodrums::isPlayableSampleFile("notes.txt"));
}

void GuiTests::fixtureLibrary()
{
    DrumModel model;
    QCOMPARE(model.sampleCount(), 17);
    QVERIFY(!model.usingSynthFallback());
    QCOMPARE(laneOptionCount(model, 0), 3);
    QCOMPARE(laneOptionCount(model, 1), 3);
    QCOMPARE(laneOptionCount(model, 2), 3);
    QCOMPARE(laneOptionCount(model, 3), 2);
    QCOMPARE(laneOptionCount(model, 4), 1);
    QCOMPARE(laneOptionCount(model, 5), 3);
    QCOMPARE(laneOptionCount(model, 6), 2);

    // Options carry relative paths so same-named files stay distinct.
    bool sawRelPath = false;
    for (const auto &v : model.sampleOptions().value(3).toList())
        sawRelPath = sawRelPath || v.toString().startsWith("Trash Crashes/");
    QVERIFY(sawRelPath);
    QCOMPARE(model.samplesDirPath(), m_fixtureRoot);
}

void GuiTests::scalarClamps()
{
    DrumModel model;
    // Tempo: internal steps/min, musical view is a quarter of it.
    QVERIFY(near(model.musicalBpm(), 125.0));
    model.setMusicalBpm(60.0);
    QVERIFY(near(model.bpm(), 240.0));
    model.setBpm(10.0);
    QVERIFY(near(model.bpm(), 20.0));
    model.setBpm(5000.0);
    QVERIFY(near(model.bpm(), 1000.0));
    model.setBpm(480.0);

    // Swing and randomness amounts clamp; booleans map to amounts.
    model.setSwing(2.0);
    QVERIFY(near(model.swing(), 0.5));
    model.setSwing(-1.0);
    QVERIFY(near(model.swing(), 0.0));
    model.setSkipAmount(2.0);
    QVERIFY(near(model.skipAmount(), 1.0) && model.randomSkip());
    model.setRandomSkip(false);
    QVERIFY(near(model.skipAmount(), 0.0) && !model.randomSkip());
    model.setRandomSkip(true);
    QVERIFY(model.skipAmount() > 0.0);
    model.setSkipAmount(0.6);

    model.setSilenceAmount(2.0);
    QVERIFY(near(model.silenceAmount(), 1.0) && model.randomSilence());
    model.setRandomSilence(false);
    QVERIFY(near(model.silenceAmount(), 0.0) && !model.randomSilence());
    model.setRandomSilence(true);
    QVERIFY(model.silenceAmount() > 0.0);

    model.setSamplesAmount(-1.0);
    QVERIFY(near(model.samplesAmount(), 0.0) && !model.randomSamples());
    model.setRandomSamples(true);
    QVERIFY(model.samplesAmount() > 0.0);
}

void GuiTests::gridEditing()
{
    DrumModel model;
    // Cell cycle: empty -> hit -> accented -> empty, with undo.
    model.clearGrid();
    QCOMPARE(model.grid().value(0).toString().at(0), QLatin1Char(' '));
    model.toggleCell(0, 0);
    QCOMPARE(model.sampleIndices().size(), 7);
    QCOMPARE(model.grid().value(0).toString().at(0), QLatin1Char('k'));
    model.toggleCell(0, 0);
    QCOMPARE(model.grid().value(0).toString().at(0), QLatin1Char('K'));
    model.toggleCell(0, 0);
    QCOMPARE(model.grid().value(0).toString().at(0), QLatin1Char(' '));
    model.undo();
    QCOMPARE(model.grid().value(0).toString().at(0), QLatin1Char('K'));
    model.redo();
    QCOMPARE(model.grid().value(0).toString().at(0), QLatin1Char(' '));

    // Drag-paint stroke commits as one undo step.
    model.beginStroke();
    model.setCellState(2, 3, 1);
    model.setCellState(2, 4, 1);
    model.endStroke();
    QCOMPARE(model.grid().value(2).toString().at(3), QLatin1Char('h'));
    model.undo();
    QCOMPARE(model.grid().value(2).toString().at(3), QLatin1Char(' '));

    // A random pattern is non-empty and undoes back to the cleared grid.
    model.randomizePattern();
    int hits = 0;
    for (int lane = 0; lane < 7; ++lane)
        for (const QChar ch : model.grid().value(lane).toString())
            if (ch != QLatin1Char(' ')) ++hits;
    QVERIFY(hits > 0);
    model.undo();
    QCOMPARE(model.grid().value(0).toString(), QString(16, QLatin1Char(' ')));
    QCOMPARE(model.grid().value(2).toString(), QString(16, QLatin1Char(' ')));
}

void GuiTests::modelWorkflow()
{
    {
        DrumModel model;
        // Generated keys/pads as the first actions must not crash (they now
        // push ring events; the ring assertions live in padEvents()).
        model.playSaw();
        model.playKick();
        for (int pad = 0; pad <= 7; ++pad) model.playPad(pad);

        // fixSamples stops sample swapping but keeps the user's amounts.
        model.setSkipAmount(0.2);
        model.setSilenceAmount(0.1);
        model.setSamplesAmount(0.5);
        model.fixSamples();
        QVERIFY(near(model.skipAmount(), 0.2));
        QVERIFY(near(model.silenceAmount(), 0.1));
        QVERIFY(near(model.samplesAmount(), 0.0));
        QVERIFY(model.playing());
        model.setPlaying(false);
        model.setSkipAmount(0.6);
        model.setSilenceAmount(0.005);

        // Presets store sample names and round-trip the selection.
        model.setSample(0, 2);
        const QString chosen = currentSampleRelPath(model, 0);
        model.savePreset("roundtrip");
        QVERIFY(model.listPresets().contains("roundtrip"));
        model.setSample(0, 0);
        model.loadPreset("roundtrip");
        QCOMPARE(currentSampleRelPath(model, 0), chosen);
        model.deletePreset("roundtrip");
        QVERIFY(!model.listPresets().contains("roundtrip"));

        // Path traversal through preset names is refused.
        model.savePreset("../evil");
        QCOMPARE(model.status(), QStringLiteral("Invalid preset name"));
        QVERIFY(!model.listPresets().contains("evil"));

        // Bundled preset patterns (presets/*.json next to build/ or in the
        // repo) are listed and loadable, cannot be deleted, and a user preset
        // saved under the same name shadows them until deleted.
        QVERIFY(model.presets().contains(QStringLiteral("dub_echo")));
        QVERIFY(model.presets().contains(QStringLiteral("boombap_dusty")));
        const QStringList bundled = model.presets();
        for (const QString &name : bundled) {
            model.loadPreset(name);
            QCOMPARE(model.preset(), name);
            for (int lane = 0; lane < 7; ++lane)
                QCOMPARE(model.grid().value(lane).toString().size(), 16);
            QVERIFY(model.grid().value(0).toString().contains(QLatin1Char('k')));
            QVERIFY(model.grid().value(1).toString().contains(QLatin1Char('s'))
                    || model.grid().value(1).toString().contains(QLatin1Char('S')));
            QVERIFY(model.musicalBpm() >= 20.0 && model.musicalBpm() <= 250.0);
            QVERIFY(model.style().isEmpty());
        }
        model.loadPreset(QStringLiteral("dub_echo"));
        QCOMPARE(model.musicalBpm(), 80.0);
        QCOMPARE(model.grid().value(0).toString().at(8), QLatin1Char('k'));
        model.deletePreset(QStringLiteral("dub_echo"));
        QVERIFY2(model.status().contains(QStringLiteral("Built-in preset")),
                 qPrintable(model.status()));
        QVERIFY(model.presets().contains(QStringLiteral("dub_echo")));
        model.savePreset(QStringLiteral("dub_echo")); // shadows the bundled copy
        QCOMPARE(model.preset(), QStringLiteral("dub_echo"));
        model.deletePreset(QStringLiteral("dub_echo"));
        QCOMPARE(model.status(), QStringLiteral("Deleted preset dub_echo"));
        QVERIFY(model.presets().contains(QStringLiteral("dub_echo")));

        // Built-in styles: pattern+tempo+swing+amounts, samples untouched.
        QCOMPARE(model.styleNames().size(), 18);
        QVERIFY(model.styleNames().contains(QStringLiteral("Hip Hop - Boom Bap")));
        QVERIFY(model.styleNames().contains(QStringLiteral("DnB - Two-Step")));
        QVERIFY(model.styleNames().contains(QStringLiteral("House - Four on the Floor")));
        QVERIFY(model.styleNames().contains(QStringLiteral("Jungle - Amen Roll")));
        QVERIFY(model.styleNames().contains(QStringLiteral("Reggae - One Drop")));
        const QString kickBeforeStyles = currentSampleRelPath(model, 0);
        const QString kickGridBefore = model.grid().value(0).toString();
        model.loadStyle(QStringLiteral("Nope - Nope"));
        QCOMPARE(model.status(), QStringLiteral("Unknown style: Nope - Nope"));
        QCOMPARE(model.grid().value(0).toString(), kickGridBefore);

        // Dirty every field a style owns, then load Boom Bap over it.
        model.savePreset(QStringLiteral("style-source"));
        model.setMusicalBpm(120.0);
        model.setSwing(0.0);
        model.setSkipAmount(0.77);
        model.setSilenceAmount(0.2);
        model.setSamplesAmount(0.5);
        model.loadStyle(QStringLiteral("Hip Hop - Boom Bap"));
        QVERIFY(near(model.musicalBpm(), 90.0));
        QVERIFY(near(model.swing(), 0.18));
        QVERIFY(near(model.skipAmount(), 0.10));
        QVERIFY(near(model.silenceAmount(), 0.005));
        QVERIFY(near(model.samplesAmount(), 0.01));
        QCOMPARE(model.style(), QStringLiteral("Hip Hop - Boom Bap"));
        QVERIFY(model.preset().isEmpty());
        QCOMPARE(currentSampleRelPath(model, 0), kickBeforeStyles);
        QCOMPARE(model.grid().value(0).toString(), QStringLiteral("k      k  k     "));
        QCOMPARE(model.grid().value(1).toString().at(4), QLatin1Char('S'));
        QCOMPARE(model.grid().value(1).toString().at(12), QLatin1Char('S'));
        QCOMPARE(model.grid().value(2).toString().at(0), QLatin1Char('H'));
        QCOMPARE(model.grid().value(6).toString().at(14), QLatin1Char('o'));
        // Editing the grid gives up the style name, and is one undo step.
        model.toggleCell(0, 1);
        QVERIFY(model.style().isEmpty());
        model.undo();
        QCOMPARE(model.grid().value(0).toString().at(1), QLatin1Char(' '));

        // DnB two-step: same backbeat, much hotter tempo, no swing.
        model.loadStyle(QStringLiteral("DnB - Two-Step"));
        QVERIFY(near(model.musicalBpm(), 174.0));
        QVERIFY(near(model.swing(), 0.0));
        QCOMPARE(model.grid().value(0).toString().at(10), QLatin1Char('k'));
        QCOMPARE(model.grid().value(1).toString().at(4), QLatin1Char('S'));
        QCOMPARE(model.grid().value(2).toString().at(2), QLatin1Char('H'));

        // Trap is the halftime exception: snare only on beat 3, and style
        // names match case-insensitively with the canonical name stored.
        model.loadStyle(QStringLiteral("hip hop - trap bounce"));
        QCOMPARE(model.style(), QStringLiteral("Hip Hop - Trap Bounce"));
        QVERIFY(near(model.musicalBpm(), 140.0));
        QCOMPARE(model.grid().value(1).toString().at(8), QLatin1Char('S'));
        QCOMPARE(model.grid().value(1).toString().at(4), QLatin1Char(' '));

        // Every style loads a complete, playable 7x16 grid.
        for (const auto &name : model.styleNames()) {
            model.loadStyle(name);
            QCOMPARE(model.style(), name);
            for (int lane = 0; lane < 7; ++lane)
                QCOMPARE(model.grid().value(lane).toString().size(), 16);
            QVERIFY(model.grid().value(0).toString().contains(QLatin1Char('k')));
            QVERIFY(model.grid().value(1).toString().contains(QLatin1Char('s'))
                      || model.grid().value(1).toString().contains(QLatin1Char('S')));
            QVERIFY(model.musicalBpm() >= 80.0 && model.musicalBpm() <= 180.0);
            QVERIFY(model.swing() >= 0.0 && model.swing() <= 0.5);
        }
        QCOMPARE(currentSampleRelPath(model, 0), kickBeforeStyles);

        // ...and loading a user preset gives up the style name in return.
        model.savePreset(QStringLiteral("style-then-preset"));
        model.loadStyle(QStringLiteral("DnB - Liquid"));
        QCOMPARE(model.style(), QStringLiteral("DnB - Liquid"));
        model.loadPreset(QStringLiteral("style-then-preset"));
        QVERIFY(model.style().isEmpty());
        QCOMPARE(model.preset(), QStringLiteral("style-then-preset"));
        model.deletePreset(QStringLiteral("style-then-preset"));
        model.deletePreset(QStringLiteral("style-source"));

        // A known-good swing survives to the settings round-trip below.
        model.setSwing(0.3);
        model.setMusicalBpm(132.0);
        model.toggleCell(1, 5); // may cycle from the loaded preset grid; just dirty the state
        model.beginStroke();
        model.setCellState(2, 0, 2); // accented hat on the downbeat: distinctive persisted state
        model.endStroke();

        // Reloading the library while the transport is running must be safe.
        model.setPlaying(true);
        model.playPad(0);
        model.reloadSamples();
        QVERIFY(!model.usingSynthFallback());
        QCOMPARE(model.sampleCount(), 17);
        model.playPad(1);
        model.setPlaying(false);
    }

    // Settings round-trip across instances (the JSON blob must preserve
    // space-padded patterns and every field).
    {
        DrumModel model2;
        QVERIFY(near(model2.swing(), 0.3));
        QVERIFY(near(model2.musicalBpm(), 132.0));
        QCOMPARE(model2.grid().value(2).toString().size(), 16);
        QCOMPARE(model2.grid().value(2).toString().at(0), QLatin1Char('H'));
        QCOMPARE(model2.sampleCount(), 17);
    }
}

void GuiTests::emptyPartialAndReload()
{
    QTemporaryDir emptyDir;
    QVERIFY(emptyDir.isValid());
    qputenv("AUTODRUMS_SAMPLES", emptyDir.path().toUtf8());
    {
        DrumModel model;
        QVERIFY(model.usingSynthFallback());
        QCOMPARE(model.sampleCount(), 0);
        for (int lane = 0; lane < 7; ++lane)
            QVERIFY(laneOptionCount(model, lane) >= 1);
        for (int pad = 0; pad <= 7; ++pad) model.playPad(pad);
        model.playSaw();
        model.playKick();
    }

    QTemporaryDir partialDir;
    QVERIFY(partialDir.isValid());
    QVERIFY(writeWav(partialDir.path() + "/kick-01.wav"));
    qputenv("AUTODRUMS_SAMPLES", partialDir.path().toUtf8());
    {
        DrumModel model;
        QVERIFY(model.usingSynthFallback());
        QCOMPARE(model.sampleCount(), 1);
        QVERIFY(model.status().contains(QStringLiteral("synthetic kit")));
    }

    // Reload picks a library up without restarting.
    qputenv("AUTODRUMS_SAMPLES", m_fixtureRoot.toUtf8());
    {
        DrumModel model;
        model.reloadSamples();
        QVERIFY(!model.usingSynthFallback());
        QCOMPARE(model.sampleCount(), 17);
    }
}

void GuiTests::sharedHandoff()
{
    DrumModel model;
    QVERIFY(!model.sharedPath().isEmpty());
    model.setBpm(640.0);
    model.setSwing(0.25);
    model.setVolume(0, 0.5);
    model.setVolume(2, 0.25);
    model.clearGrid();
    model.toggleCell(0, 0); // 'k'
    model.setPlaying(true);

    AdShared *sh = ad_shared_open(model.sharedPath().toLocal8Bit().constData(), 0);
    QVERIFY2(sh, "shared file was not created by the model");
    AdParams p;
    QVERIFY(ad_shared_read_params(sh, &p));
    QCOMPARE(p.bpm, 640.0);
    QCOMPARE(p.swing, 0.25);
    QCOMPARE(p.playing, 1);
    QVERIFY(p.seed != 0);
    QCOMPARE(QString::fromLatin1(p.grid[0], 16).at(0), QLatin1Char('k'));
    QCOMPARE(p.lane_vol[0], 0.5f);
    QCOMPARE(p.lane_vol[2], 0.25f);
    const QString rel0 = currentSampleRelPath(model, 0);
    QCOMPARE(QString::fromLocal8Bit(p.sample_path[0]),
             QFileInfo(m_fixtureRoot + '/' + rel0).absoluteFilePath());
    const unsigned long long epoch0 = p.reload_epoch[0];
    QVERIFY(epoch0 >= 1);

    // Changing the selected sample bumps the epoch and the absolute path.
    const int count0 = laneOptionCount(model, 0);
    QVERIFY(count0 >= 2);
    const int oldIdx = model.sampleIndices().value(0).toInt();
    model.setSample(0, (oldIdx + 1) % count0);
    QVERIFY(ad_shared_read_params(sh, &p));
    QCOMPARE(QString::fromLocal8Bit(p.sample_path[0]),
             QFileInfo(m_fixtureRoot + '/' + currentSampleRelPath(model, 0)).absoluteFilePath());
    QVERIFY(p.reload_epoch[0] > epoch0);

    model.setPlaying(false);
    QVERIFY(ad_shared_read_params(sh, &p));
    QCOMPARE(p.playing, 0);
    ad_shared_close(sh);

    // A synth-fallback lane publishes an empty path (the plugin's own kit).
    QTemporaryDir emptyDir;
    QVERIFY(emptyDir.isValid());
    qputenv("AUTODRUMS_SAMPLES", emptyDir.path().toUtf8());
    DrumModel synthModel;
    sh = ad_shared_open(synthModel.sharedPath().toLocal8Bit().constData(), 0);
    QVERIFY(sh);
    QVERIFY(ad_shared_read_params(sh, &p));
    QVERIFY(QString::fromLocal8Bit(p.sample_path[0]).isEmpty());
    ad_shared_close(sh);
}

void GuiTests::padEvents()
{
    DrumModel model;
    model.playPad(3);
    model.playKick();
    model.playSaw();
    model.playPad(7);

    AdShared *sh = ad_shared_open(model.sharedPath().toLocal8Bit().constData(), 0);
    QVERIFY(sh);
    AdEvent e;
    QVERIFY(ad_shared_pop_event(sh, &e));
    QCOMPARE(int(e.type), int(AD_EV_PAD));
    QCOMPARE(int(e.a), 3);
    QVERIFY(ad_shared_pop_event(sh, &e));
    QCOMPARE(int(e.type), int(AD_EV_KICK));
    QCOMPARE(int(e.a), 0);
    QVERIFY(ad_shared_pop_event(sh, &e));
    QCOMPARE(int(e.type), int(AD_EV_SAW));
    // playSaw picks a low bass freq x4: a/4 must land near the bass list.
    static const double bass[] = {16.35, 17.32, 18.35, 19.45, 20.60, 21.83,
                                  23.12, 24.50, 25.96, 27.50, 29.14, 30.87};
    bool sawOk = false;
    for (double f : bass) sawOk = sawOk || qAbs(double(e.a) - f * 4.0) < 1.0;
    QVERIFY2(sawOk, qPrintable(QStringLiteral("saw freq %1 not in bass list x4").arg(e.a)));
    QVERIFY(ad_shared_pop_event(sh, &e));
    QCOMPARE(int(e.type), int(AD_EV_PAD));
    QCOMPARE(int(e.a), 7);
    QVERIFY(!ad_shared_pop_event(sh, &e)); // ring drained
    ad_shared_close(sh);
}

void GuiTests::stepPolling()
{
    DrumModel model;
    AdShared *sh = ad_shared_open(model.sharedPath().toLocal8Bit().constData(), 0);
    QVERIFY(sh);
    // Simulate what the plugin publishes on a step tick.
    sh->running = 1;
    sh->current_step = 6;
    sh->step_serial = 1;
    sh->hit_mask = 0x5;
    sh->in_level_db = -12.0f;
    sh->out_level_db = -9.0f;
    sh->voices = 3;
    sh->clock_linked = 1;
    sh->clock_playing = 1;
    sh->clock_bpm = 128.0;
    sh->clock_swing = 0.15;
    ad_shared_close(sh);

    QTest::qWait(80); // the 33 ms meter poll must pick the step up
    QCOMPARE(model.currentStep(), 6);
    QCOMPARE(model.hitMask(), 0x5);
    QCOMPARE(model.hitLane(), 0);
    QCOMPARE(model.hitStep(), 6);
    QVERIFY(model.pluginRunning());
    QVERIFY(qAbs(model.levelIn() - -12.0) < 0.01);
    QVERIFY(qAbs(model.levelOut() - -9.0) < 0.01);
    QCOMPARE(model.voices(), 3);
    QVERIFY(model.clockLinked());
    QVERIFY(model.clockPlaying());
    QCOMPARE(model.clockBpm(), 128.0);
    QCOMPARE(model.clockSwing(), 0.15);
}

void GuiTests::chainToggleWithFakeCtl()
{
    const QString confDir = m_tmp->path() + "/config/pipewire/pipewire.conf.d";
    QDir().mkpath(confDir);
    const QString conf = confDir + "/90-autodrums-sink.conf";
    const QString log = m_tmp->path() + "/ctl.log";
    const QString ctl = writeScript(m_tmp->path(), "autodrums-ctl",
        QStringLiteral("#!/bin/sh\n"
                       "printf '%s\\n' \"$*\" >> '%1'\n"
                       "case \"$1\" in\n"
                       "  status)\n"
                       "    echo 'plugin:   /tmp/autodrums.so'\n"
                       "    echo \"conf:     $(if [ -f '%2' ]; then echo '%2'; else echo '(none)'; fi)\"\n"
                       "    echo 'target:   dryrun.sink'\n"
                       "    inp=system; [ -f \"$(dirname '%2')/input.marker\" ] && inp=$(cat \"$(dirname '%2')/input.marker\"); echo \"input:    $inp\"\n"
                       "    byp=no; [ -f \"$(dirname '%2')/bypassed.marker\" ] && byp=yes; echo \"bypassed: $byp\"\n"
                       "    ;;\n"
                       "  on)  rm -f \"$(dirname '%2')/bypassed.marker\"; echo 'chain enabled' > '%2'; echo 'autodrums chain enabled (target: dryrun.sink)' ;;\n"
                       "  off) rm -f '%2' \"$(dirname '%2')/bypassed.marker\"; echo 'removed autodrums config' ;;\n"
                       "  bypass) touch \"$(dirname '%2')/bypassed.marker\"; echo 'bypassed: all streams go straight to hardware' ;;\n"
                       "  use) rm -f \"$(dirname '%2')/bypassed.marker\"; echo 'default sink -> autodrums' ;;\n"
                       "  sources) printf 'alsa_input.pci.hw-mic\\tBuilt-in Microphone\\n' ;;\n"
                       "  sinks) printf 'dryrun.sink\\tDry-run Sink\\n' ;;\n"
                       "  input) printf '%s' \"$2\" > \"$(dirname '%2')/input.marker\"; echo \"input -> $2 (chain restarting)\" ;;\n"
                       "  output) echo \"output -> $2 (chain restarting)\" ;;\n"
                       "esac\n").arg(log, conf));
    QVERIFY(!ctl.isEmpty());

    DrumModel eq(ctl);
    QTRY_VERIFY_WITH_TIMEOUT(!eq.chainOn(), 3000);
    eq.toggleChain();
    QVERIFY(eq.chainBusy());
    QTRY_VERIFY_WITH_TIMEOUT(!eq.chainBusy(), 5000);
    QVERIFY2(QFile::exists(conf), "fake ctl on did not write the config");
    QVERIFY2(eq.status().contains("enabled"), qPrintable(eq.status()));
    QTRY_VERIFY_WITH_TIMEOUT(eq.chainOn(), 5000);
    // true chain bypass toggle + device pickers (fake ctl handles both)
    eq.toggleChainBypass();
    QTRY_VERIFY_WITH_TIMEOUT(eq.chainBypassed() && !eq.chainBusy(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(eq.inputLabels().size() >= 2 && eq.outputLabels().size() >= 1, 5000);
    QCOMPARE(eq.inputLabels().value(0), QStringLiteral("System audio (autodrums.sink)"));
    QCOMPARE(eq.input(), QStringLiteral("System audio (autodrums.sink)"));
    QCOMPARE(eq.inputIndex(), 0);
    QCOMPARE(eq.inputRaw(), QStringLiteral("system"));
    eq.setInputIndex(1);
    QCOMPARE(eq.input(), QStringLiteral("Built-in Microphone"));
    QCOMPARE(eq.inputIndex(), 1); // the ComboBox binds on this, not on the label
    QCOMPARE(eq.inputRaw(), QStringLiteral("alsa_input.pci.hw-mic"));
    QTRY_VERIFY_WITH_TIMEOUT(!eq.chainBusy(), 5000);
    QVERIFY2(eq.status().contains(QStringLiteral("input -> alsa_input.pci.hw-mic")),
             qPrintable(eq.status()));
    eq.setOutputIndex(0); // already selected: no command, no restart
    QTRY_VERIFY_WITH_TIMEOUT(!eq.chainBusy(), 5000);
    eq.setInputIndex(0);
    QTRY_VERIFY_WITH_TIMEOUT(!eq.chainBusy(), 5000);
    QCOMPARE(eq.input(), QStringLiteral("System audio (autodrums.sink)"));
    QCOMPARE(eq.inputIndex(), 0);
    eq.toggleChain();
    QTRY_VERIFY_WITH_TIMEOUT(!eq.chainBusy(), 5000);
    QVERIFY(!QFile::exists(conf));
    QTRY_VERIFY_WITH_TIMEOUT(!eq.chainOn(), 5000);
    QFile f(log);
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QString calls = QString::fromLatin1(f.readAll());
    QVERIFY(calls.contains("status"));
    QVERIFY(calls.contains("on"));
    QVERIFY(calls.contains("off"));
}

// While autodrums is a hururack slot the rack owns routing: the model must
// report racked (slot 0 from the stub `hururack`), so Main.qml disables the
// pickers and the ctl refuses input/output/retarget (ctl-check covers the
// refusal). A stub exiting 1 (--slot-of rc 1, or the binary absent) must
// leave the model exactly as today.
void GuiTests::rackedLocksRouting()
{
    const QString dir = m_tmp->path() + "/rackbin";
    QVERIFY(QDir().mkpath(dir));
    const QString rackBin = writeScript(dir, "hururack",
        "#!/bin/sh\nif [ \"$1\" = --slot-of ]; then echo 0; exit 0; fi\nexit 1\n");
    const QString rackCtl = writeScript(dir, "hururack-ctl",
        "#!/bin/sh\n"
        "case \"$1\" in\n"
        "  status) printf 'conf:     /tmp/90-hururack-sink.conf\\ntarget:   dryrun.sink\\ninput:    system\\nbypassed: no\\n' ;;\n"
        "esac\n");
    // Standalone ctl passed explicitly: once the rack stub stops claiming
    // the slot, its status (conf absent) is what clears chainOn — no
    // reliance on a system-installed autodrums-ctl.
    const QString ctl = writeScript(dir, "autodrums-ctl",
        "#!/bin/sh\n"
        "case \"$1\" in\n"
        "  status) printf 'conf:     (none)\\ntarget:   dryrun.sink\\ninput:    system\\nbypassed: no\\n' ;;\n"
        "  sources) printf 'alsa_input.pci.hw-mic\\tBuilt-in Microphone\\n' ;;\n"
        "  sinks) printf 'dryrun.sink\\tDry-run Sink\\n' ;;\n"
        "esac\n");
    QVERIFY(!rackBin.isEmpty() && !rackCtl.isEmpty() && !ctl.isEmpty());
    qputenv("AUTODRUMS_RACK_BIN", rackBin.toUtf8());
    qputenv("AUTODRUMS_RACK_CTL", rackCtl.toUtf8());

    DrumModel eq(ctl);
    QTRY_VERIFY_WITH_TIMEOUT(eq.racked(), 3000);
    QCOMPARE(eq.rackSlot(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(eq.chainOn(), 3000);

    // The stub now says "not a slot": the next poll must clear the lock.
    QVERIFY(!writeScript(dir, "hururack", "#!/bin/sh\nexit 1\n").isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!eq.racked(), 8000);
    QCOMPARE(eq.rackSlot(), -1);
    QTRY_VERIFY_WITH_TIMEOUT(!eq.chainOn(), 3000);
}

QTEST_MAIN(GuiTests)
#include "gui_tests.moc"
