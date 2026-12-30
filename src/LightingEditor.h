#pragma once

#include <QElapsedTimer>
#include <QWidget>

#include "LightingScene.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTreeWidget;
class QTreeWidgetItem;
class QTimer;
class SceneTimeline;
class RegionPreview;

class LightingEditor : public QWidget
{
    Q_OBJECT

public:
    LightingEditor(std::vector<Lighting::Scene> scenes, int selected, int speed, QWidget* parent = nullptr);
    const std::vector<Lighting::Scene>& Scenes() const { return scenes; }
    const Lighting::Scene& ActiveScene() const { return scenes[selected]; }
    int ActiveIndex() const { return selected; }
    void SetDevices(std::vector<Lighting::Device> devices);
    void SetPlaybackStatus(const QString& output, bool matched, double master, double audio, bool audioAvailable);
    bool IsPreviewPlaying() const { return playing && isVisible(); }
    void SetInputs(const Lighting::Inputs& value);

signals:
    void Changed(bool restart);
    void OutputRequested();
    void StopRequested();
    void PlaybackSpeedChanged(int percent);

private:
    struct Region
    {
        Lighting::Target target;
        QString name;
        bool available = true;
    };
    struct Edit
    {
        std::vector<Lighting::Scene> scenes;
        int selected;
    };

    Lighting::Scene& Scene() { return scenes[selected]; }
    Lighting::Track* Track();
    Lighting::Frame* Frame();
    void BuildUi();
    void RefreshScenes();
    void RefreshInspector();
    void RefreshPreview();
    void RebuildRegions();
    void RebuildPreview();
    void SelectScene(int index);
    void SelectTrack(int row, int time);
    void SetTime(int time);
    void Remember();
    void Restore(std::vector<Edit>& from, std::vector<Edit>& to);
    void FinishEdit(bool restart = false);
    void AddTrack(bool pixels);
    void RetargetTrack();
    void AddPreset(Lighting::Effect effect);
    void EditPattern();
    void AddFrame(int row, int time);
    void MoveFrame(int row, int from, int to);
    void ApplyFrame(Lighting::Frame frame);
    void MoveTrack(int direction);
    void TogglePreview();
    void StopPreview();

    std::vector<Lighting::Scene> scenes;
    int selected = 0;
    int selectedTrack = -1;
    int selectedFrame = -1;
    int time = 0;
    qint64 elapsedTime = 0;
    bool playing = false;
    QElapsedTimer previewClock;
    Lighting::PlaybackClock previewPosition;
    int playbackSpeed;
    double master = 1.0;
    double audio = 1.0;
    bool audioAvailable = false;
    Lighting::Inputs inputs;
    std::vector<Edit> undoHistory;
    std::vector<Edit> redoHistory;
    std::vector<Lighting::Device> devices;
    std::vector<Region> regions;
    std::vector<std::vector<Lighting::Layer>> previewLayers;
    QTreeWidget* regionTree = nullptr;
    RegionPreview* preview = nullptr;
    SceneTimeline* timeline = nullptr;
    QComboBox* scenePicker = nullptr;
    QSpinBox* duration = nullptr;
    QCheckBox* loop = nullptr;
    QPushButton* undo = nullptr;
    QPushButton* redo = nullptr;
    QPushButton* play = nullptr;
    QPushButton* output = nullptr;
    QPushButton* stop = nullptr;
    QPushButton* addRegion = nullptr;
    QPushButton* addPixels = nullptr;
    QPushButton* retarget = nullptr;
    QPushButton* patternButton = nullptr;
    QPushButton* addKey = nullptr;
    QPushButton* removeKey = nullptr;
    QPushButton* removeTrack = nullptr;
    QPushButton* trackUp = nullptr;
    QPushButton* trackDown = nullptr;
    QLabel* regionInfo = nullptr;
    QLabel* timeLabel = nullptr;
    QLabel* outputStatus = nullptr;
    QLineEdit* trackName = nullptr;
    QLabel* trackTarget = nullptr;
    QCheckBox* mute = nullptr;
    QCheckBox* audioTrack = nullptr;
    QSpinBox* frameTime = nullptr;
    QSpinBox* frameLevel = nullptr;
    QComboBox* curve = nullptr;
    QPushButton* frameColor = nullptr;
    QTimer* timer = nullptr;
};
