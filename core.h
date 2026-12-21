#pragma once

// DrumModel — the drum machine's state and audio engine, exposed to QML.
// The beat generator, the 7x16 pattern grid, the sample pool, the random
// beat behaviour, the transport and the settings all live here; QML only
// renders and forwards input.

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QTimer>
#include <QVariantList>
#include <QJsonObject>

#include <vector>
#include <random>

struct Mix_Chunk;

class DrumModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(double bpm READ bpm WRITE setBpm NOTIFY bpmChanged)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY playingChanged)
    Q_PROPERTY(bool randomSkip READ randomSkip WRITE setRandomSkip NOTIFY randomChanged)
    Q_PROPERTY(bool randomSilence READ randomSilence WRITE setRandomSilence NOTIFY randomChanged)
    Q_PROPERTY(bool randomSamples READ randomSamples WRITE setRandomSamples NOTIFY randomChanged)
    Q_PROPERTY(QVariantList grid READ grid WRITE setGrid NOTIFY gridChanged)
    Q_PROPERTY(int currentStep READ currentStep NOTIFY currentStepChanged)
    Q_PROPERTY(int hitLane READ hitLane NOTIFY hitChanged)
    Q_PROPERTY(int hitStep READ hitStep NOTIFY hitChanged)
    Q_PROPERTY(QVariantList volumes READ volumes WRITE setVolumes NOTIFY volumesChanged)
    Q_PROPERTY(QVariantList sampleIndices READ sampleIndices NOTIFY sampleIndicesChanged)
    Q_PROPERTY(QVariantList sampleOptions READ sampleOptions NOTIFY sampleOptionsChanged)
    Q_PROPERTY(QString output READ output NOTIFY outputChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString preset READ preset WRITE setPreset NOTIFY presetChanged)
    Q_PROPERTY(QStringList presets READ presets NOTIFY presetsChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyChanged)
    Q_PROPERTY(int laneCount READ laneCount CONSTANT)
    Q_PROPERTY(int stepCount READ stepCount CONSTANT)
    Q_PROPERTY(QStringList laneNames READ laneNames CONSTANT)
    Q_PROPERTY(QStringList laneKeys READ laneKeys CONSTANT)

public:
    explicit DrumModel(QObject *parent = nullptr);
    ~DrumModel() override;

    int laneCount() const { return 7; }
    int stepCount() const { return 16; }
    QStringList laneNames() const { return {"KICK", "SNARE", "HAT", "CRASH", "TOM", "RIDE", "OPHAT"}; }
    QStringList laneKeys() const { return {"A", "W/F", "S", "D", "Q", "E", "X"}; }

    double bpm() const { return m_bpm; }
    bool playing() const { return m_playing; }
    bool randomSkip() const { return m_randomSkip; }
    bool randomSilence() const { return m_randomSilence; }
    bool randomSamples() const { return m_randomSamples; }
    QVariantList grid() const { return m_gridVar; }
    int currentStep() const { return m_currentStep; }
    int hitLane() const { return m_hitLane; }
    int hitStep() const { return m_hitStep; }
    QVariantList volumes() const { return m_volumesVar; }
    QVariantList sampleIndices() const { return m_sampleIndicesVar; }
    QVariantList sampleOptions() const { return m_sampleOptionsVar; }
    QString output() const { return m_output; }
    QString status() const { return m_status; }
    QString preset() const { return m_preset; }
    QStringList presets() const { return m_presets; }
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }

    void setBpm(double value);
    void setPlaying(bool value);
    void setRandomSkip(bool value);
    void setRandomSilence(bool value);
    void setRandomSamples(bool value);
    void setGrid(const QVariantList &grid);
    void setVolumes(const QVariantList &volumes);
    void setSampleIndices(const QVariantList &indices);
    void setPreset(const QString &name);

    Q_INVOKABLE void togglePlay();
    Q_INVOKABLE void toggleCell(int lane, int step);
    Q_INVOKABLE void playPad(int index);       // 0-6 instruments, 7 = delayed snare
    Q_INVOKABLE void playSaw();                // 'v'
    Q_INVOKABLE void playKick();               // 'b'
    Q_INVOKABLE void randomizeSamples();
    Q_INVOKABLE void fixSamples();
    Q_INVOKABLE void randomizePattern();
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE QStringList listPresets();
    Q_INVOKABLE void savePreset(const QString &name);
    Q_INVOKABLE void loadPreset(const QString &name);
    Q_INVOKABLE void outputIndices();
    Q_INVOKABLE void setVolume(int lane, double volume);
    Q_INVOKABLE void setSample(int lane, int index);
    Q_INVOKABLE void setCurrentStep(int step);
    Q_INVOKABLE void clearGrid();
    Q_INVOKABLE void seed();

signals:
    void bpmChanged();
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
    void historyChanged();

private:
    bool loadSamples();
    void pickRandomSamples();
    void playLane(int lane, int volume = 128);
    void playSnareDelay();
    void playBeat();
    void refreshOutput();
    void refreshSampleIndices();
    void pushUndo();
    QVariantList gridToVariant() const;
    void commitGrid();
    void restoreGrid(const QString &snapshot);
    QString samplesDir() const;
    QString presetPath(const QString &name) const;
    QJsonObject toJson() const;
    void fromJson(const QJsonObject &obj);
    void rebuildOptions();
    void loadSettings();
    void saveSettings();
    void setStatus(const QString &status);

    std::vector<Mix_Chunk *> m_samples;
    bool m_sdlOpened = false;
    bool m_mixOpened = false;
    QVector<QStringList> m_sampleNames;      // filenames per lane, parallel to m_laneSamples
    QVector<QVector<int>> m_laneSamples;     // raw sample indices per lane
    QVector<int> m_current;                  // raw sample index per lane (-1 = none)
    QVector<int> m_sampleIndices;            // index into the lane's option list per lane
    QVector<QString> m_patterns;             // 7 strings of 16 chars
    QVector<QString> m_undo, m_redo;

    double m_bpm = 500.0;
    bool m_playing = false;
    bool m_randomSkip = true;
    bool m_randomSilence = true;
    bool m_randomSamples = true;
    int m_currentStep = 0;
    int m_hitLane = -1;
    int m_hitStep = -1;
    QVector<double> m_volumes = {1.0, 1.0, 0.8, 0.8, 0.8, 0.7, 0.6};
    QVariantList m_gridVar;
    QVariantList m_volumesVar;
    QVariantList m_sampleIndicesVar;
    QVariantList m_sampleOptionsVar;
    QString m_output;
    QString m_status = "ready";
    QString m_preset;
    QStringList m_presets;

    QTimer m_beatTimer;
    std::mt19937 m_rng{std::random_device{}()};
    QString m_configPath;
};
