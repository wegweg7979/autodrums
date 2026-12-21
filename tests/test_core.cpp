// Headless checks for DrumModel and the sample classifier.
// Runs under ctest with QT_QPA_PLATFORM=offscreen and SDL_AUDIODRIVER=dummy:
// fixture WAVs are written to a temp dir, no real audio device or sample
// library is needed (the synth fallback covers the empty-library case).

#include "core.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTextStream>

#include <cmath>

namespace {

int failures = 0;

void check(bool ok, const char *label)
{
    if (!ok) {
        ++failures;
        QTextStream(stderr) << "FAIL: " << label << '\n';
    }
}

void checkEq(long long got, long long want, const char *label)
{
    if (got != want) {
        ++failures;
        QTextStream(stderr) << "FAIL: " << label << " (got " << got << ", want " << want << ")\n";
    }
}

bool near(double a, double b) { return std::abs(a - b) < 1e-9; }

// Minimal valid PCM WAV (silence), enough for SDL_mixer to accept.
bool writeWav(const QString &path)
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

} // namespace

int main(int argc, char *argv[])
{
    // Isolate settings/data before Qt computes any standard path, so
    // rerunning the test never inherits state from a previous run.
    static QTemporaryDir testHome;
    qputenv("XDG_CONFIG_HOME", (testHome.path() + "/config").toUtf8());
    qputenv("XDG_DATA_HOME", (testHome.path() + "/data").toUtf8());
    QCoreApplication app(argc, argv);

    // --- classifier -------------------------------------------------------
    using autodrums::laneForSamplePath;
    checkEq(laneForSamplePath("kick-01.wav"), 0, "kick basename");
    checkEq(laneForSamplePath("Studio/Kick Drum A.wav"), 0, "kick words");
    checkEq(laneForSamplePath("Acoustic snare-02.wav"), 1, "snare basename");
    checkEq(laneForSamplePath("CYCdh_K1-SdSt-06.wav"), 1, "snare stick");
    checkEq(laneForSamplePath("ElecK05-Clap01.wav"), 1, "clap is a snare-layer hit");
    checkEq(laneForSamplePath("CYCdh_Sab_ClHat-10.wav"), 2, "closed hat");
    checkEq(laneForSamplePath("KHats Clsd-03.wav"), 2, "closed hat in words");
    checkEq(laneForSamplePath("Acoustic/KHats PdHat-01.wav"), 2, "pedal hat");
    checkEq(laneForSamplePath("Acoustic Hat-04.wav"), 2, "plain hat");
    checkEq(laneForSamplePath("CYCdh_TrashA-01.wav"), 3, "trash crash");
    checkEq(laneForSamplePath("Kit/China-01.wav"), 3, "china is a crash");
    checkEq(laneForSamplePath("Kit13/CYCdh_K4Tom-02.wav"), 4, "tom");
    checkEq(laneForSamplePath("CYCdh_ElecK01-Cymbal.wav"), 5, "default cymbal is the ride");
    checkEq(laneForSamplePath("DarkRide-01.wav"), 5, "ride");
    checkEq(laneForSamplePath("CYCdh_K3OpHat-01.wav"), 6, "open hat");
    checkEq(laneForSamplePath("KHats Open-02.wav"), 6, "open hat in words");
    checkEq(laneForSamplePath("Kit/KHats HlfOp-01.wav"), 6, "half-open hat");
    checkEq(laneForSamplePath("Snares/LudwigA-01.wav"), 1, "snare from parent folder");
    checkEq(laneForSamplePath("Hi Hats/Acoustic-01.wav"), 2, "hat from parent folder");
    checkEq(laneForSamplePath("Cymbals/Trash-01.wav"), 3, "crash from parent folder");
    checkEq(laneForSamplePath("Kicks/SnareHit-01.wav"), 1, "basename beats parent folder");
    checkEq(laneForSamplePath("Kurz/Perc-01.wav"), -1, "percussion is not a lane");
    checkEq(laneForSamplePath("Kit/FX01.wav"), -1, "fx is not a lane");

    check(autodrums::isPlayableSampleFile("a.WAV"), "uppercase extension accepted");
    check(autodrums::isPlayableSampleFile("a.Ogg"), "ogg accepted");
    check(!autodrums::isPlayableSampleFile("loop-140bpm.wav"), "loop file excluded");
    check(!autodrums::isPlayableSampleFile("drumloop120.wav"), "loop in name excluded");
    check(!autodrums::isPlayableSampleFile("notes.txt"), "text file excluded");

    // --- model over a fixture library -------------------------------------
    QTemporaryDir samplesDir;
    check(samplesDir.isValid(), "temp samples dir");
    const QString root = samplesDir.path();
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
    for (const auto &name : fixtures) check(writeWav(root + "/" + name), "write fixture");

    qputenv("AUTODRUMS_SAMPLES", root.toUtf8());
    {
        DrumModel model;
        checkEq(model.sampleCount(), 17, "all playable fixtures pooled");
        check(!model.usingSynthFallback(), "real samples, no synth fallback");
        checkEq(laneOptionCount(model, 0), 3, "kick lane count");
        checkEq(laneOptionCount(model, 1), 3, "snare lane count");
        checkEq(laneOptionCount(model, 2), 3, "closed hat lane count");
        checkEq(laneOptionCount(model, 3), 2, "crash lane count");
        checkEq(laneOptionCount(model, 4), 1, "tom lane count");
        checkEq(laneOptionCount(model, 5), 3, "ride lane count");
        checkEq(laneOptionCount(model, 6), 2, "open hat lane count");

        // Options carry relative paths so same-named files stay distinct.
        bool sawRelPath = false;
        for (const auto &v : model.sampleOptions().value(3).toList())
            sawRelPath = sawRelPath || v.toString().startsWith("Trash Crashes/");
        check(sawRelPath, "sample options use relative paths");

        // Tempo: internal steps/min, musical view is a quarter of it.
        check(near(model.musicalBpm(), 125.0), "default 500 steps/min is 125 bpm");
        model.setMusicalBpm(60.0);
        check(near(model.bpm(), 240.0), "setMusicalBpm scales x4");
        model.setBpm(10.0);
        check(near(model.bpm(), 20.0), "bpm clamped at low end");
        model.setBpm(5000.0);
        check(near(model.bpm(), 1000.0), "bpm clamped at high end");
        model.setBpm(480.0);

        // Swing and randomness amounts clamp; booleans map to amounts.
        model.setSwing(2.0);
        check(near(model.swing(), 0.5), "swing clamped high");
        model.setSwing(-1.0);
        check(near(model.swing(), 0.0), "swing clamped low");
        model.setSkipAmount(2.0);
        check(near(model.skipAmount(), 1.0) && model.randomSkip(), "skip amount clamped, bool follows");
        model.setRandomSkip(false);
        check(near(model.skipAmount(), 0.0) && !model.randomSkip(), "bool off zeroes amount");
        model.setRandomSkip(true);
        check(model.skipAmount() > 0.0, "bool on restores default amount");
        model.setSkipAmount(0.6);

        // Cell cycle: empty -> hit -> accented -> empty, with undo.
        model.clearGrid();
        check(model.grid().value(0).toString().at(0) == QLatin1Char(' '), "cleared cell empty");
        model.toggleCell(0, 0);
        checkEq(model.sampleIndices().size(), 7, "indices sane");
        const QString after1 = model.grid().value(0).toString();
        check(after1.at(0) == QLatin1Char('k'), "first toggle sets hit");
        model.toggleCell(0, 0);
        check(model.grid().value(0).toString().at(0) == QLatin1Char('K'), "second toggle accents");
        model.toggleCell(0, 0);
        check(model.grid().value(0).toString().at(0) == QLatin1Char(' '), "third toggle clears");
        model.undo();
        check(model.grid().value(0).toString().at(0) == QLatin1Char('K'), "undo restores accent");
        model.redo();
        check(model.grid().value(0).toString().at(0) == QLatin1Char(' '), "redo reapplies clear");

        // Drag-paint stroke commits as one undo step.
        model.beginStroke();
        model.setCellState(2, 3, 1);
        model.setCellState(2, 4, 1);
        model.endStroke();
        check(model.grid().value(2).toString().at(3) == QLatin1Char('h'), "stroke painted");
        model.undo();
        check(model.grid().value(2).toString().at(3) == QLatin1Char(' '), "stroke undone as one step");

        // Generated keys can be the very first action: they must open the
        // mixer themselves instead of silently failing.
        model.playSaw();
        model.playKick();

        // Playing every pad (incl. synth-free real samples) must not crash.
        for (int pad = 0; pad <= 7; ++pad) model.playPad(pad);

        // fixSamples stops sample swapping but keeps the user's amounts.
        model.setSkipAmount(0.2);
        model.setSilenceAmount(0.1);
        model.setSamplesAmount(0.5);
        model.fixSamples();
        check(near(model.skipAmount(), 0.2), "fixSamples keeps skip amount");
        check(near(model.silenceAmount(), 0.1), "fixSamples keeps silence amount");
        check(near(model.samplesAmount(), 0.0), "fixSamples stops sample swapping");
        check(model.playing(), "fixSamples starts playback");
        model.setPlaying(false);
        model.setSkipAmount(0.6);
        model.setSilenceAmount(0.005);

        // Presets store sample names and round-trip the selection.
        model.setSample(0, 2);
        const QString chosen = currentSampleRelPath(model, 0);
        model.savePreset("roundtrip");
        check(model.listPresets().contains("roundtrip"), "preset listed after save");
        model.setSample(0, 0);
        model.loadPreset("roundtrip");
        check(currentSampleRelPath(model, 0) == chosen, "preset restores sample by name");
        model.deletePreset("roundtrip");
        check(!model.listPresets().contains("roundtrip"), "preset deleted");

        // Path traversal through preset names is refused.
        model.savePreset("../evil");
        check(model.status() == QStringLiteral("Invalid preset name"), "traversal preset refused");
        check(!model.listPresets().contains("evil"), "no traversal preset written");

        // Built-in styles: pattern+tempo+swing+amounts, samples untouched.
        checkEq(model.styleNames().size(), 6, "six built-in styles");
        check(model.styleNames().contains(QStringLiteral("Hip Hop - Boom Bap")), "hip hop styles listed");
        check(model.styleNames().contains(QStringLiteral("DnB - Two-Step")), "dnb styles listed");
        const QString kickBeforeStyles = currentSampleRelPath(model, 0);
        const QString kickGridBefore = model.grid().value(0).toString();
        model.loadStyle(QStringLiteral("Nope - Nope"));
        check(model.status() == QStringLiteral("Unknown style: Nope - Nope"), "unknown style refused in status");
        check(model.grid().value(0).toString() == kickGridBefore, "unknown style leaves grid alone");

        // Dirty every field a style owns, then load Boom Bap over it.
        model.savePreset(QStringLiteral("style-source"));
        model.setMusicalBpm(120.0);
        model.setSwing(0.0);
        model.setSkipAmount(0.77);
        model.setSilenceAmount(0.2);
        model.setSamplesAmount(0.5);
        model.loadStyle(QStringLiteral("Hip Hop - Boom Bap"));
        check(near(model.musicalBpm(), 90.0), "boom bap tempo");
        check(near(model.swing(), 0.18), "boom bap swing");
        check(near(model.skipAmount(), 0.10), "boom bap skip amount");
        check(near(model.silenceAmount(), 0.005), "boom bap silence amount");
        check(near(model.samplesAmount(), 0.01), "boom bap samples amount");
        check(model.style() == QStringLiteral("Hip Hop - Boom Bap"), "style name set");
        check(model.preset().isEmpty(), "loading a style clears the preset name");
        check(currentSampleRelPath(model, 0) == kickBeforeStyles, "style leaves sample selection alone");
        check(model.grid().value(0).toString() == QStringLiteral("k      k  k     "), "boom bap kick");
        check(model.grid().value(1).toString().at(4) == QLatin1Char('S'), "boom bap snare on 2");
        check(model.grid().value(1).toString().at(12) == QLatin1Char('S'), "boom bap snare on 4");
        check(model.grid().value(2).toString().at(0) == QLatin1Char('H'), "boom bap accented hat");
        check(model.grid().value(6).toString().at(14) == QLatin1Char('o'), "boom bap open hat");
        // Editing the grid gives up the style name, and is one undo step.
        model.toggleCell(0, 1);
        check(model.style().isEmpty(), "editing clears the style name");
        model.undo();
        check(model.grid().value(0).toString().at(1) == QLatin1Char(' '), "style edit undone");

        // DnB two-step: same backbeat, much hotter tempo, no swing.
        model.loadStyle(QStringLiteral("DnB - Two-Step"));
        check(near(model.musicalBpm(), 174.0), "two-step tempo");
        check(near(model.swing(), 0.0), "two-step swing");
        check(model.grid().value(0).toString().at(10) == QLatin1Char('k'), "two-step syncopated kick");
        check(model.grid().value(1).toString().at(4) == QLatin1Char('S'), "two-step snare on 2");
        check(model.grid().value(2).toString().at(2) == QLatin1Char('H'), "two-step accented offbeat hat");

        // Trap is the halftime exception: snare only on beat 3, and style
        // names match case-insensitively with the canonical name stored.
        model.loadStyle(QStringLiteral("hip hop - trap bounce"));
        check(model.style() == QStringLiteral("Hip Hop - Trap Bounce"), "style name canonicalised");
        check(near(model.musicalBpm(), 140.0), "trap tempo");
        check(model.grid().value(1).toString().at(8) == QLatin1Char('S'), "trap snare on 3 only");
        check(model.grid().value(1).toString().at(4) == QLatin1Char(' '), "trap has no backbeat snare");

        // Every style loads a complete, playable 7x16 grid.
        for (const auto &name : model.styleNames()) {
            model.loadStyle(name);
            check(model.style() == name, "every style loads by name");
            for (int lane = 0; lane < 7; ++lane)
                checkEq(model.grid().value(lane).toString().size(), 16, "style grid is 7x16");
            check(model.grid().value(0).toString().contains(QLatin1Char('k')), "every style has kick");
            check(model.grid().value(1).toString().contains(QLatin1Char('s'))
                      || model.grid().value(1).toString().contains(QLatin1Char('S')),
                  "every style has snare");
            check(model.musicalBpm() >= 80.0 && model.musicalBpm() <= 180.0, "style tempo in range");
            check(model.swing() >= 0.0 && model.swing() <= 0.5, "style swing in range");
        }
        check(currentSampleRelPath(model, 0) == kickBeforeStyles, "styles never touch samples");

        // ...and loading a user preset gives up the style name in return.
        model.savePreset(QStringLiteral("style-then-preset"));
        model.loadStyle(QStringLiteral("DnB - Liquid"));
        check(model.style() == QStringLiteral("DnB - Liquid"), "liquid style loads");
        model.loadPreset(QStringLiteral("style-then-preset"));
        check(model.style().isEmpty(), "loading a preset clears the style name");
        check(model.preset() == QStringLiteral("style-then-preset"), "preset name set");
        model.deletePreset(QStringLiteral("style-then-preset"));
        model.deletePreset(QStringLiteral("style-source"));

        // A known-good swing survives to the settings round-trip below.
        model.setSwing(0.3);
        model.setMusicalBpm(132.0);
        model.toggleCell(1, 5); // may cycle from the loaded preset grid; just dirty the state
        model.beginStroke();
        model.setCellState(2, 0, 2); // accented hat on the downbeat: distinctive persisted state
        model.endStroke();

        // Reloading the library while the transport is running must halt the
        // playing channels before their chunks are freed.
        model.setPlaying(true);
        model.playPad(0);
        model.reloadSamples();
        check(!model.usingSynthFallback(), "reload while playing finds the library");
        checkEq(model.sampleCount(), 17, "reload while playing keeps every sample");
        model.playPad(1);
        model.setPlaying(false);
    }

    // Settings round-trip across instances (the JSON blob must preserve
    // space-padded patterns and every field).
    {
        DrumModel model2;
        check(near(model2.swing(), 0.3), "swing persisted across instances");
        check(near(model2.musicalBpm(), 132.0), "tempo persisted across instances");
        check(model2.grid().value(2).toString().size() == 16, "pattern width persisted");
        check(model2.grid().value(2).toString().at(0) == QLatin1Char('H'), "accented downbeat persisted");
        checkEq(model2.sampleCount(), 17, "samples rescanned on second instance");
    }

    // --- no samples: synth kit takes over ---------------------------------
    QTemporaryDir emptyDir;
    qputenv("AUTODRUMS_SAMPLES", emptyDir.path().toUtf8());
    {
        DrumModel model;
        check(model.usingSynthFallback(), "synth fallback when library empty");
        checkEq(model.sampleCount(), 0, "no real samples counted");
        for (int lane = 0; lane < 7; ++lane)
            check(laneOptionCount(model, lane) >= 1, "every lane has a synth sample");
        for (int pad = 0; pad <= 7; ++pad) model.playPad(pad);
        model.playSaw();
        model.playKick();
    }

    // --- partial library: some lanes synth, banner/status must say so ------
    QTemporaryDir partialDir;
    check(writeWav(partialDir.path() + "/kick-01.wav"), "write partial fixture");
    qputenv("AUTODRUMS_SAMPLES", partialDir.path().toUtf8());
    {
        DrumModel model;
        check(model.usingSynthFallback(), "partial library uses synth for empty lanes");
        checkEq(model.sampleCount(), 1, "partial library counts the real sample");
        check(model.status().contains(QStringLiteral("synthetic kit")), "partial library status mentions the synth fill");
    }

    // Reload picks a library up without restarting.
    qputenv("AUTODRUMS_SAMPLES", root.toUtf8());
    {
        DrumModel model;
        model.reloadSamples();
        check(!model.usingSynthFallback(), "reload finds the library");
        checkEq(model.sampleCount(), 17, "reload pools the library");
    }

    QTextStream(stdout) << (failures == 0 ? "all checks passed" : "FAILURES") << '\n';
    return failures == 0 ? 0 : 1;
}
