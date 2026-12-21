#pragma once

// DrumModel — the drum machine's state and audio engine, exposed to QML.
// The beat generator, the 7x16 pattern grid, the sample pool, the random
// beat behaviour, the transport and the settings all live here; QML only
// renders and forwards input.
//
// Sample files are classified by name (see laneForSamplePath) and loaded
// lazily: scanning a large library only records paths, the audio data is
// read the first time a sample actually plays. Lanes with no sample files
// fall back to a built-in synthesized kit, so the machine always makes
// sound even before the (optional, 267 MB) MusicRadar samples are fetched.

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QTimer>
#include <QVariantList>
#include <QJsonObject>

#include <array>
#include <chrono>
#include <memory>
#include <random>
#include <vector>

struct Mix_Chunk;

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

public:
    explicit DrumModel(QObject *parent = nullptr);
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
    // louder; an accented kick ('K') also echoes 100 ms later.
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

private:
    struct Sample {
        QString relPath;                        // relative to the samples dir ("<synth: …>" for synth)
        QString absPath;                        // empty for synth samples
        bool synth = false;
        Mix_Chunk *chunk = nullptr;             // loaded lazily
        bool loadTried = false;
        std::unique_ptr<int16_t[]> ownedData;   // synth buffer backing chunk
        int frames = 0;                         // synth frame count
    };

    struct Generated {
        Mix_Chunk *chunk = nullptr;
        std::unique_ptr<int16_t[]> data;
        ~Generated();
    };

    bool ensureAudio();
    bool openAudioDevice(bool dummy);
    Mix_Chunk *ensureChunk(int lane, int index);
    Mix_Chunk *chunkForLane(int lane);
    int playChunk(Mix_Chunk *chunk, int volume);
    void freeAllChunks();
    bool loadSamples(const QStringList &preserveNames = {});
    void pickRandomSamples();
    void playLane(int lane, double velocity = 1.0, bool flash = true);
    void playSnareDelay();
    void playStep();
    void onBeatTimeout();
    int delayAfterStep(int step) const;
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
    double roll() { return std::uniform_real_distribution<double>(0.0, 1.0)(m_rng); }

    std::array<std::vector<Sample>, 7> m_lanes;
    std::array<int, 7> m_currentIdx = {-1, -1, -1, -1, -1, -1, -1};
    std::vector<std::unique_ptr<Generated>> m_generated;
    bool m_sdlOpened = false;
    bool m_mixOpened = false;
    bool m_usingDummy = false;
    std::chrono::steady_clock::time_point m_lastAudioRetry{};
    int m_stealChannel = 0;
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

    QTimer m_beatTimer;
    std::chrono::steady_clock::time_point m_deadline{};
    std::vector<std::chrono::steady_clock::time_point> m_tapTimes;
    std::mt19937 m_rng{std::random_device{}()};
    QString m_configPath;
};
