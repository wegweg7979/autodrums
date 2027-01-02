#pragma once

// DrumModel — the drum machine's state, exposed to QML.
// The 7x16 pattern grid, the sample pool, the random amounts, presets and
// styles live here; QML only renders and forwards input. Audio is not made
// here any more: every edit is written to the shared file the LADSPA plugin
// reads (see commitParams), pad/generated-key presses go through its event
// ring, and pollMeters reads back the step, hits and levels the plugin
// publishes there.
//
// Sample files are classified by name (see laneForSamplePath) and only their
// paths are recorded live: the plugin decodes the selected WAV itself. Lanes
// with no sample files fall back to the plugin's built-in synthesized kit.

#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>
#include <QVariantList>
#include <QJsonObject>

#include <array>
#include <chrono>
#include <cstdint>
#include <random>
#include <vector>

#include "autodrums_shared.h"

namespace autodrums {

// The lane (0-6) a sample file belongs to, judged from its basename first
// and its parent directory names second; -1 when it is not a drum hit for
// any lane (percussion one-shots, FX, ...). bpm/loop files are not judged
// here — see isPlayableSampleFile.
int laneForSamplePath(const QString &path);

// True for audio files autodrums will pool: a supported extension
// (case-insensitive) whose basename is not a bpm/loop file.
bool isPlayableSampleFile(const QString &path);

} // namespace autodrums

class DrumModel : public QObject
{
    Q_OBJECT
    // bpm is steps per minute (16 steps = one bar of 4/4, so a musical
    // tempo of 125 bpm is 500 steps/min). musicalBpm is what the UI shows.
    Q_PROPERTY(double bpm READ bpm WRITE setBpm NOTIFY bpmChanged)
    Q_PROPERTY(double musicalBpm READ musicalBpm WRITE setMusicalBpm NOTIFY bpmChanged)
    Q_PROPERTY(double swing READ swing WRITE setSwing NOTIFY swingChanged)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY playingChanged)
    Q_PROPERTY(bool randomSkip READ randomSkip WRITE setRandomSkip NOTIFY randomChanged)
    Q_PROPERTY(bool randomSilence READ randomSilence WRITE setRandomSilence NOTIFY randomChanged)
    Q_PROPERTY(bool randomSamples READ randomSamples WRITE setRandomSamples NOTIFY randomChanged)
    Q_PROPERTY(double skipAmount READ skipAmount WRITE setSkipAmount NOTIFY randomChanged)
    Q_PROPERTY(double silenceAmount READ silenceAmount WRITE setSilenceAmount NOTIFY randomChanged)
    Q_PROPERTY(double samplesAmount READ samplesAmount WRITE setSamplesAmount NOTIFY randomChanged)
    Q_PROPERTY(QVariantList grid READ grid WRITE setGrid NOTIFY gridChanged)
    Q_PROPERTY(int currentStep READ currentStep NOTIFY currentStepChanged)
    Q_PROPERTY(int hitLane READ hitLane NOTIFY hitChanged)
    Q_PROPERTY(int hitMask READ hitMask NOTIFY hitChanged)
    Q_PROPERTY(int hitStep READ hitStep NOTIFY hitChanged)
    Q_PROPERTY(QVariantList volumes READ volumes WRITE setVolumes NOTIFY volumesChanged)
    Q_PROPERTY(QVariantList sampleIndices READ sampleIndices NOTIFY sampleIndicesChanged)
    Q_PROPERTY(QVariantList sampleOptions READ sampleOptions NOTIFY sampleOptionsChanged)
    // `output` is the legacy sample summary ("k:kick.wav s:…"); the chain
    // output device is `outputRaw` below, so the old name stays untouched.
    Q_PROPERTY(QString output READ output NOTIFY outputChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString preset READ preset WRITE setPreset NOTIFY presetChanged)
    Q_PROPERTY(QStringList presets READ presets NOTIFY presetsChanged)
    // Built-in styles are not user presets: they live in code, cannot be
    // saved over or deleted, and setting one never touches the sample or
    // volume selection. `style` is the last style loaded ("" when the grid
    // has since been edited or a user preset loaded).
    Q_PROPERTY(QStringList styleNames READ styleNames CONSTANT)
    Q_PROPERTY(QString style READ style WRITE setStyle NOTIFY styleChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyChanged)
    Q_PROPERTY(int laneCount READ laneCount CONSTANT)
    Q_PROPERTY(int stepCount READ stepCount CONSTANT)
    Q_PROPERTY(QStringList laneNames READ laneNames CONSTANT)
    Q_PROPERTY(QStringList laneKeys READ laneKeys CONSTANT)
    Q_PROPERTY(int sampleCount READ sampleCount NOTIFY samplesChanged)
    Q_PROPERTY(bool usingSynthFallback READ usingSynthFallback NOTIFY samplesChanged)
    Q_PROPERTY(QString samplesDirPath READ samplesDirPath NOTIFY samplesChanged)
    // What the plugin publishes back through the shared file.
    Q_PROPERTY(bool pluginRunning READ pluginRunning NOTIFY metersChanged)
    Q_PROPERTY(double levelIn READ levelIn NOTIFY metersChanged)
    Q_PROPERTY(double levelOut READ levelOut NOTIFY metersChanged)
    Q_PROPERTY(int voices READ voices NOTIFY metersChanged)
    // Master clock follower state (published by the plugin).
    Q_PROPERTY(bool clockLinked READ clockLinked NOTIFY metersChanged)
    Q_PROPERTY(bool clockPlaying READ clockPlaying NOTIFY metersChanged)
    Q_PROPERTY(double clockBpm READ clockBpm NOTIFY metersChanged)
    Q_PROPERTY(double clockSwing READ clockSwing NOTIFY metersChanged)
    Q_PROPERTY(QString sharedPath READ sharedPath CONSTANT)
    Q_PROPERTY(QString ctlPath READ ctlPath CONSTANT)
    // Chain control (autodrums-ctl / hururack-ctl), like the other windows.
    Q_PROPERTY(bool chainOn READ chainOn NOTIFY chainChanged)
    Q_PROPERTY(bool chainBusy READ chainBusy NOTIFY chainChanged)
    Q_PROPERTY(bool chainBypassed READ chainBypassed NOTIFY chainChanged)
    Q_PROPERTY(bool racked READ racked NOTIFY chainChanged)
    Q_PROPERTY(int rackSlot READ rackSlot NOTIFY chainChanged)
    Q_PROPERTY(QStringList inputLabels READ inputLabels NOTIFY devicesChanged)
    Q_PROPERTY(QStringList outputLabels READ outputLabels NOTIFY devicesChanged)
    Q_PROPERTY(QString input READ input NOTIFY devicesChanged)
    Q_PROPERTY(QString outputRaw READ outputRaw NOTIFY devicesChanged)
    Q_PROPERTY(QString inputRaw READ inputRaw NOTIFY devicesChanged)
    Q_PROPERTY(int inputIndex READ inputIndex NOTIFY devicesChanged)
    Q_PROPERTY(int outputIndex READ outputIndex NOTIFY devicesChanged)

public:
    explicit DrumModel(const QString &ctlPath = {}, QObject *parent = nullptr);
    ~DrumModel() override;

    int laneCount() const { return 7; }
    int stepCount() const { return 16; }
    QStringList laneNames() const { return {"KICK", "SNARE", "HAT", "CRASH", "TOM", "RIDE", "OPHAT"}; }
    QStringList laneKeys() const { return {"A", "W/F", "S", "D", "Q", "E", "X"}; }

    double bpm() const { return m_bpm; }
    double musicalBpm() const { return m_bpm / 4.0; }
    double swing() const { return m_swing; }
    bool playing() const { return m_playing; }
    bool randomSkip() const { return m_skipAmount > 0.0; }
    bool randomSilence() const { return m_silenceAmount > 0.0; }
    bool randomSamples() const { return m_samplesAmount > 0.0; }
    double skipAmount() const { return m_skipAmount; }
    double silenceAmount() const { return m_silenceAmount; }
    double samplesAmount() const { return m_samplesAmount; }
    QVariantList grid() const { return m_gridVar; }
    int currentStep() const { return m_currentStep; }
    int hitLane() const { return m_hitLane; }
    int hitMask() const { return m_hitMask; }
    int hitStep() const { return m_hitStep; }
    QVariantList volumes() const { return m_volumesVar; }
    QVariantList sampleIndices() const { return m_sampleIndicesVar; }
    QVariantList sampleOptions() const { return m_sampleOptionsVar; }
    QString output() const { return m_output; }
    QString status() const { return m_status; }
    QString preset() const { return m_preset; }
    QStringList presets() const { return m_presets; }
    QStringList styleNames() const;
    QString style() const { return m_style; }
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    int sampleCount() const { return m_realSampleCount; }
    bool usingSynthFallback() const { return m_usingSynth; }
    QString samplesDirPath() const { return m_samplesDir; }
    bool pluginRunning() const { return m_running; }
    double levelIn() const { return m_levelIn; }
    double levelOut() const { return m_levelOut; }
    int voices() const { return m_voices; }
    bool clockLinked() const { return m_clockLinked; }
    bool clockPlaying() const { return m_clockPlaying; }
    double clockBpm() const { return m_clockBpm; }
    double clockSwing() const { return m_clockSwing; }
    QString sharedPath() const { return m_sharedPath; }
    QString ctlPath() const { return m_ctlPath; }
    bool chainOn() const { return m_chainOn; }
    bool chainBusy() const { return m_chainBusy; }
    bool chainBypassed() const { return m_chainBypassed; }
    bool racked() const { return m_racked; }
    int rackSlot() const { return m_rackSlot; }
    QStringList inputLabels() const { return m_inputLabels; }
    QStringList outputLabels() const { return m_outputLabels; }
    QString input() const
    {
        const int i = m_inputRaws.indexOf(m_inputRaw);
        return i >= 0 ? m_inputLabels.value(i) : m_inputRaw;
    }
    QString inputRaw() const { return m_inputRaw; }
    QString outputRaw() const { return m_outputRaw; }
    // Indexes for the in/out ComboBoxes. Binding currentIndex on a *label* is
    // both ambiguous (two devices can share a description) and dead after the
    // first activation (ComboBox assigns the property, which kills the
    // binding), so the picker binds on the index derived from the raw name.
    int inputIndex() const
    {
        const int i = m_inputRaws.indexOf(m_inputRaw);
        return i >= 0 ? i : 0;
    }
    int outputIndex() const
    {
        const int i = m_outputRaws.indexOf(m_outputRaw);
        return i >= 0 ? i : 0;
    }

    void setBpm(double value);
    void setMusicalBpm(double value) { setBpm(value * 4.0); }
    void setSwing(double value);
    void setPlaying(bool value);
    void setRandomSkip(bool value);
    void setRandomSilence(bool value);
    void setRandomSamples(bool value);
    void setSkipAmount(double value);
    void setSilenceAmount(double value);
    void setSamplesAmount(double value);
    void setGrid(const QVariantList &grid);
    void setVolumes(const QVariantList &volumes);
    void setSampleIndices(const QVariantList &indices);
    void setPreset(const QString &name);
    void setStyle(const QString &name);

    Q_INVOKABLE void togglePlay();
    // Cycles a cell empty -> hit -> accented -> empty. Accented cells play
    // louder; an accented kick ('K') also echoes 100 ms later in the plugin.
    Q_INVOKABLE void toggleCell(int lane, int step);
    // Drag-painting: beginStroke() snapshots the grid, setCellState() edits
    // without touching history, endStroke() commits one undo step.
    // state: 0 = empty, 1 = hit, 2 = accented.
    Q_INVOKABLE void beginStroke();
    Q_INVOKABLE void setCellState(int lane, int step, int state);
    Q_INVOKABLE void endStroke();
    Q_INVOKABLE void playPad(int index);       // 0-6 instruments, 7 = delayed snare
    Q_INVOKABLE void playSaw();                // 'v'
    Q_INVOKABLE void playKick();               // 'b'
    Q_INVOKABLE void tapTempo();
    Q_INVOKABLE void randomizeSamples();
    Q_INVOKABLE void fixSamples();
    Q_INVOKABLE void randomizePattern();
    Q_INVOKABLE void reloadSamples();
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE QStringList listPresets();
    Q_INVOKABLE void savePreset(const QString &name);
    Q_INVOKABLE void loadPreset(const QString &name);
    Q_INVOKABLE void deletePreset(const QString &name);
    // loadStyle applies a built-in style's pattern, tempo, swing and
    // randomness amounts as one undo step. Names match case-insensitively;
    // an unknown name only sets the status line.
    Q_INVOKABLE void loadStyle(const QString &name);
    Q_INVOKABLE void outputIndices();
    Q_INVOKABLE void setVolume(int lane, double volume);
    Q_INVOKABLE void setSample(int lane, int index);
    Q_INVOKABLE void setCurrentStep(int step);
    Q_INVOKABLE void clearGrid();
    Q_INVOKABLE void seed();
    Q_INVOKABLE void toggleChain();
    Q_INVOKABLE void toggleChainBypass();
    Q_INVOKABLE void setInputIndex(int index);
    Q_INVOKABLE void setOutputIndex(int index);
    Q_INVOKABLE void refreshDevices();
    Q_INVOKABLE void demoSeed();

signals:
    void bpmChanged();
    void swingChanged();
    void playingChanged();
    void randomChanged();
    void gridChanged();
    void currentStepChanged();
    void hitChanged();
    void volumesChanged();
    void sampleIndicesChanged();
    void sampleOptionsChanged();
    void outputChanged();
    void statusChanged();
    void presetChanged();
    void presetsChanged();
    void styleChanged();
    void historyChanged();
    void samplesChanged();
    void metersChanged();
    void chainChanged();
    void devicesChanged();

private slots:
    void pollMeters();
    void refreshChain();
    void refreshChainStatus();
    QString activeCtlPath() const;
    void runCtlAction(const QString &action, const QStringList &args, const QString &busyText);
    void startDeviceFetch(bool sources);
    void parseDevices(bool sources, const QString &out);

private:
    struct Sample {
        QString relPath;                        // relative to the samples dir ("<synth: …>" for synth)
        QString absPath;                        // empty for synth samples
        bool synth = false;
    };

    bool loadSamples(const QStringList &preserveNames = {});
    void pickRandomSamples();
    void setHits(int mask, int step);
    void refreshOutput();
    void refreshSampleIndices();
    void pushUndo();
    void pushUndoSnapshot(const QString &snapshot);
    QString snapshotGrid() const;
    QVariantList gridToVariant() const;
    void commitGrid();
    void restoreGrid(const QString &snapshot);
    void setCellChar(int lane, int step, QChar ch);
    int cellState(int lane, int step) const;
    QString samplesDir() const;
    QString presetPath(const QString &name) const;
    QJsonObject toJson() const;
    void fromJson(const QJsonObject &obj);
    void rebuildOptions();
    void loadSettings();
    void saveSettings();
    void setStatus(const QString &status);
    void commitParams();
    void seedDemoDevices();
    double roll() { return std::uniform_real_distribution<double>(0.0, 1.0)(m_rng); }

    std::array<std::vector<Sample>, 7> m_lanes;
    std::array<int, 7> m_currentIdx = {-1, -1, -1, -1, -1, -1, -1};
    int m_realSampleCount = 0;
    int m_synthLaneCount = 0;
    bool m_usingSynth = false;
    QString m_samplesDir;

    QVector<QString> m_patterns;             // 7 strings of 16 chars
    QVector<QString> m_undo, m_redo;
    QString m_strokeSnapshot;

    double m_bpm = 500.0;                    // steps per minute (125 musical bpm)
    double m_swing = 0.0;                    // 0..0.5
    bool m_playing = false;
    double m_skipAmount = 0.6;
    double m_silenceAmount = 0.005;
    double m_samplesAmount = 0.01;
    int m_currentStep = 0;
    int m_hitLane = -1;
    int m_hitMask = 0;
    int m_hitStep = -1;
    int m_hitSerial = 0;
    QVector<double> m_volumes = {1.0, 1.0, 0.8, 0.8, 0.8, 0.7, 0.6};
    QVariantList m_gridVar;
    QVariantList m_volumesVar;
    QVariantList m_sampleIndicesVar;
    QVariantList m_sampleOptionsVar;
    QString m_output;
    QString m_status = "ready";
    QString m_preset;
    QStringList m_presets;
    QString m_style;

    std::vector<std::chrono::steady_clock::time_point> m_tapTimes;
    std::mt19937 m_rng{std::random_device{}()};
    QString m_configPath;

    // Shared state with the plugin (params out, published state in).
    AdShared *m_shared = nullptr;
    QString m_sharedPath;
    QString m_ctlPath;
    uint32_t m_seed = 1;
    std::array<QString, 7> m_lastPath;
    std::array<unsigned long long, 7> m_epoch{};
    unsigned int m_lastSerial = 0;
    double m_levelIn = -120.0;
    double m_levelOut = -120.0;
    int m_voices = 0;
    bool m_running = false;
    bool m_clockLinked = false;
    bool m_clockPlaying = false;
    double m_clockBpm = 0.0;
    double m_clockSwing = 0.0;

    // Chain control (autodrums-ctl asynchronously, like the other windows).
    bool m_chainOn = false;
    bool m_chainBusy = false;
    QProcess *m_ctlProc = nullptr;
    bool m_chainBypassed = false;
    // hururack slot membership (`hururack --slot-of autodrums`), refreshed
    // from the chain poll: while racked the rack owns routing.
    bool m_racked = false;
    int m_rackSlot = -1;
    QProcess *m_probeProc = nullptr;
    QString m_rackBinPath;
    QString m_rackCtlPath;
    QStringList m_inputRaws{QStringLiteral("system")};
    QStringList m_inputLabels{QStringLiteral("System audio (autodrums.sink)")};
    QStringList m_outputRaws;
    QStringList m_outputLabels;
    QString m_inputRaw = QStringLiteral("system");
    QString m_outputRaw;
    QProcess *m_devProc = nullptr;
    bool m_demo = false;
    QTimer m_meterPoll, m_chainPoll;
};
