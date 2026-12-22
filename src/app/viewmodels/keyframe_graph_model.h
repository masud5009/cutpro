#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"

#include <cutpro/core/model/keyframe_ops.h>

#include <QObject>
#include <QString>
#include <QVariantList>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace cutpro::app {

// ViewModel driving the Premiere-style Value & Speed Cubic Bezier Curve Editor
// (`KeyframeGraphPanel.qml`, pure LGPLv3 QML `Canvas`).
class KeyframeGraphModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool panelVisible READ panelVisible WRITE setPanelVisible NOTIFY panelVisibleChanged)
    Q_PROPERTY(bool hasTargetClip READ hasTargetClip NOTIFY graphChanged)
    Q_PROPERTY(QString clipId READ clipId NOTIFY graphChanged)
    Q_PROPERTY(QString clipName READ clipName NOTIFY graphChanged)
    Q_PROPERTY(double clipStartSeconds READ clipStartSeconds NOTIFY graphChanged)
    Q_PROPERTY(double clipDurationSeconds READ clipDurationSeconds NOTIFY graphChanged)

    Q_PROPERTY(double playheadClipLocalSeconds READ playheadClipLocalSeconds NOTIFY playheadChanged)
    Q_PROPERTY(bool playheadInsideClip READ playheadInsideClip NOTIFY playheadChanged)
    Q_PROPERTY(bool isAtKeyframe READ isAtKeyframe NOTIFY playheadChanged)
    Q_PROPERTY(bool hasPrevKeyframe READ hasPrevKeyframe NOTIFY playheadChanged)
    Q_PROPERTY(bool hasNextKeyframe READ hasNextKeyframe NOTIFY playheadChanged)
    Q_PROPERTY(double currentEvaluatedValue READ currentEvaluatedValue NOTIFY playheadChanged)
    Q_PROPERTY(double currentEvaluatedSpeed READ currentEvaluatedSpeed NOTIFY playheadChanged)

    Q_PROPERTY(QVariantList availableChannels READ availableChannels NOTIFY graphChanged)
    Q_PROPERTY(int activeChannelId READ activeChannelId WRITE setActiveChannelId NOTIFY graphChanged)
    Q_PROPERTY(QString activeChannelName READ activeChannelName NOTIFY graphChanged)
    Q_PROPERTY(QString activeChannelUnit READ activeChannelUnit NOTIFY graphChanged)
    Q_PROPERTY(double activeChannelDisplayScale READ activeChannelDisplayScale NOTIFY graphChanged)
    Q_PROPERTY(double channelMinRaw READ channelMinRaw NOTIFY graphChanged)
    Q_PROPERTY(double channelMaxRaw READ channelMaxRaw NOTIFY graphChanged)

    // 0 = Value Graph, 1 = Speed Graph (`dValue / dSeconds`)
    Q_PROPERTY(int graphMode READ graphMode WRITE setGraphMode NOTIFY graphChanged)
    Q_PROPERTY(bool isChannelAnimated READ isChannelAnimated NOTIFY graphChanged)
    Q_PROPERTY(int keyframeCount READ keyframeCount NOTIFY graphChanged)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged)
    Q_PROPERTY(int selectedInterpolation READ selectedInterpolation NOTIFY selectionChanged)
    Q_PROPERTY(int selectedTangentMode READ selectedTangentMode NOTIFY selectionChanged)

    Q_PROPERTY(QVariantList keyframeNodes READ keyframeNodes NOTIFY graphChanged)
    Q_PROPERTY(QVariantList valueSamples READ valueSamples NOTIFY graphChanged)
    Q_PROPERTY(QVariantList speedSamples READ speedSamples NOTIFY graphChanged)
    Q_PROPERTY(double graphMinValue READ graphMinValue NOTIFY graphChanged)
    Q_PROPERTY(double graphMaxValue READ graphMaxValue NOTIFY graphChanged)

public:
    enum GraphMode : int {
        ValueGraph = 0,
        SpeedGraph = 1,
    };
    Q_ENUM(GraphMode)

    KeyframeGraphModel(ProjectController& projectController,
                       TimelineController& timelineController,
                       PlaybackController& playbackController,
                       QObject* parent = nullptr);

    [[nodiscard]] bool panelVisible() const noexcept { return panelVisible_; }
    void setPanelVisible(bool visible);
    Q_INVOKABLE void togglePanel();

    [[nodiscard]] bool hasTargetClip() const;
    [[nodiscard]] QString clipId() const;
    [[nodiscard]] QString clipName() const;
    [[nodiscard]] double clipStartSeconds() const;
    [[nodiscard]] double clipDurationSeconds() const;

    [[nodiscard]] double playheadClipLocalSeconds() const;
    [[nodiscard]] bool playheadInsideClip() const;
    [[nodiscard]] bool isAtKeyframe() const;
    [[nodiscard]] bool hasPrevKeyframe() const;
    [[nodiscard]] bool hasNextKeyframe() const;
    [[nodiscard]] double currentEvaluatedValue() const;
    [[nodiscard]] double currentEvaluatedSpeed() const;

    [[nodiscard]] QVariantList availableChannels() const;
    [[nodiscard]] int activeChannelId() const noexcept {
        return static_cast<int>(activeChannel_);
    }
    void setActiveChannelId(int channelId);
    [[nodiscard]] QString activeChannelName() const;
    [[nodiscard]] QString activeChannelUnit() const;
    [[nodiscard]] double activeChannelDisplayScale() const;
    [[nodiscard]] double channelMinRaw() const;
    [[nodiscard]] double channelMaxRaw() const;

    [[nodiscard]] int graphMode() const noexcept { return static_cast<int>(graphMode_); }
    void setGraphMode(int mode);

    [[nodiscard]] bool isChannelAnimated() const;
    [[nodiscard]] int keyframeCount() const;
    [[nodiscard]] int selectedCount() const noexcept {
        return static_cast<int>(selectedIndices_.size());
    }
    [[nodiscard]] int selectedInterpolation() const;
    [[nodiscard]] int selectedTangentMode() const;

    [[nodiscard]] QVariantList keyframeNodes() const { return cachedNodes_; }
    [[nodiscard]] QVariantList valueSamples() const { return cachedValueSamples_; }
    [[nodiscard]] QVariantList speedSamples() const { return cachedSpeedSamples_; }
    [[nodiscard]] double graphMinValue() const noexcept { return cachedGraphMin_; }
    [[nodiscard]] double graphMaxValue() const noexcept { return cachedGraphMax_; }

    // Selection management
    Q_INVOKABLE void selectKeyframe(int index, bool additive = false);
    Q_INVOKABLE void toggleSelectKeyframe(int index);
    Q_INVOKABLE void selectKeyframesInRect(double minTimeSec,
                                           double maxTimeSec,
                                           double minRawVal,
                                           double maxRawVal,
                                           bool additive = false);
    Q_INVOKABLE void selectAllKeyframes();
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE bool isKeyframeSelected(int index) const;
    [[nodiscard]] QVariantList selectedIndices() const;

    // Navigation & Focus helpers
    Q_INVOKABLE void focusChannel(int channelId, bool openPanel = true);
    Q_INVOKABLE void focusClipKeyframe(const QString& targetClipId, double clipLocalSeconds);
    Q_INVOKABLE void seekClipLocalSeconds(double clipLocalSeconds);
    Q_INVOKABLE bool seekToPrevKeyframe();
    Q_INVOKABLE bool seekToNextKeyframe();

    // Drag gesture coalescing boundaries (`1 drag = 1 Ctrl+Z step`)
    Q_INVOKABLE void beginInteractiveDrag();
    Q_INVOKABLE void endInteractiveDrag();

    // Undoable keyframe & Bezier tangent mutations
    Q_INVOKABLE bool toggleKeyframeAtPlayhead();
    Q_INVOKABLE bool addOrUpdateKeyframeAt(double clipLocalSeconds, double rawValue);
    Q_INVOKABLE bool moveSelectedKeyframes(double deltaTimeSeconds,
                                           double deltaRawValue,
                                           bool coalesce = true);
    Q_INVOKABLE bool scaleSelectedKeyframes(double anchorTimeSeconds,
                                            double scaleFactor,
                                            bool coalesce = false);
    Q_INVOKABLE bool deleteSelectedKeyframes();
    Q_INVOKABLE bool setTangentHandle(int keyframeIndex,
                                      bool isOutHandle,
                                      double dtSecondsOffset,
                                      double dvRawOffset,
                                      bool coalesce = true);
    Q_INVOKABLE bool setSelectedInterpolation(int interpolationMode);
    Q_INVOKABLE bool setSelectedTangentMode(int tangentMode);
    Q_INVOKABLE bool applyEasingPreset(int presetId);

Q_SIGNALS:
    void panelVisibleChanged();
    void graphChanged();
    void selectionChanged();
    void playheadChanged();

private:
    struct SelectedContext {
        const core::Track* track = nullptr;
        const core::Clip* clip = nullptr;
    };

    [[nodiscard]] SelectedContext findSelectedClip() const;
    [[nodiscard]] core::RationalTime currentClampedLocalTime(const core::Clip& clip) const;
    [[nodiscard]] bool isChannelApplicableToClip(const core::Track& track,
                                                 const core::Clip& clip,
                                                 core::KeyframeChannelId channel) const;
    void ensureValidActiveChannelForSelection();
    void rebuildCachedGraphSamples();
    bool executeKeyframeEdit(const std::string& mergeKey,
                             const std::string& description,
                             const std::function<bool(core::Clip&)>& mutator);

    ProjectController& projectController_;
    TimelineController& timelineController_;
    PlaybackController& playbackController_;

    bool panelVisible_ = false;
    core::KeyframeChannelId activeChannel_ = core::KeyframeChannelId::Opacity;
    GraphMode graphMode_ = ValueGraph;
    QString lastSelectedClipId_;
    std::vector<std::size_t> selectedIndices_;
    std::uint64_t dragEpoch_ = 1;

    QVariantList cachedNodes_;
    QVariantList cachedValueSamples_;
    QVariantList cachedSpeedSamples_;
    double cachedGraphMin_ = 0.0;
    double cachedGraphMax_ = 1.0;
};

} // namespace cutpro::app
