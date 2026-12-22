#pragma once

#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <cstdint>
#include <functional>

namespace cutpro::app {

// Context-aware Inspector & Viewport Gizmo ViewModel bound to the selected timeline clip.
// Exposes Transform2D, Crop, Opacity, Rich Text styling & In/Out/Loop animations,
// Sticker loop & speed controls, Audio Gain/Pan/Fade/Mute, and `ViewportGizmoMapper` queries.
class InspectorModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY clipChanged)
    Q_PROPERTY(quint64 stateRevision READ stateRevision NOTIFY clipChanged)
    Q_PROPERTY(QString clipName READ clipName NOTIFY clipChanged)
    Q_PROPERTY(QString clipTimingText READ clipTimingText NOTIFY clipChanged)
    Q_PROPERTY(bool hasVideoControls READ hasVideoControls NOTIFY clipChanged)
    Q_PROPERTY(bool isVisualClip READ isVisualClip NOTIFY clipChanged)
    Q_PROPERTY(bool isTextClip READ isTextClip NOTIFY clipChanged)
    Q_PROPERTY(bool isStickerClip READ isStickerClip NOTIFY clipChanged)
    Q_PROPERTY(bool hasAudioControls READ hasAudioControls NOTIFY clipChanged)

    // Spatial Transform2D & Crop
    Q_PROPERTY(double posX READ posX WRITE setPosX NOTIFY clipChanged)
    Q_PROPERTY(double posY READ posY WRITE setPosY NOTIFY clipChanged)
    Q_PROPERTY(double scale READ scale WRITE setScale NOTIFY clipChanged)
    Q_PROPERTY(double rotationDegrees READ rotationDegrees WRITE setRotationDegrees NOTIFY clipChanged)
    Q_PROPERTY(double opacity READ opacity WRITE setOpacity NOTIFY clipChanged)
    Q_PROPERTY(double cropLeft READ cropLeft WRITE setCropLeft NOTIFY clipChanged)
    Q_PROPERTY(double cropRight READ cropRight WRITE setCropRight NOTIFY clipChanged)
    Q_PROPERTY(double cropTop READ cropTop WRITE setCropTop NOTIFY clipChanged)
    Q_PROPERTY(double cropBottom READ cropBottom WRITE setCropBottom NOTIFY clipChanged)

    // Rich Text (`TextClipSource`) properties
    Q_PROPERTY(QString textContent READ textContent WRITE setTextContent NOTIFY clipChanged)
    Q_PROPERTY(QString fontFamily READ fontFamily WRITE setFontFamily NOTIFY clipChanged)
    Q_PROPERTY(double fontSize READ fontSize WRITE setFontSize NOTIFY clipChanged)
    Q_PROPERTY(bool bold READ bold WRITE setBold NOTIFY clipChanged)
    Q_PROPERTY(bool italic READ italic WRITE setItalic NOTIFY clipChanged)
    Q_PROPERTY(int textAlignment READ textAlignment WRITE setTextAlignment NOTIFY clipChanged)
    Q_PROPERTY(double letterSpacing READ letterSpacing WRITE setLetterSpacing NOTIFY clipChanged)
    Q_PROPERTY(double lineHeight READ lineHeight WRITE setLineHeight NOTIFY clipChanged)
    Q_PROPERTY(QString textFillColor READ textFillColor WRITE setTextFillColor NOTIFY clipChanged)

    Q_PROPERTY(bool strokeEnabled READ strokeEnabled WRITE setStrokeEnabled NOTIFY clipChanged)
    Q_PROPERTY(QString strokeColor READ strokeColor WRITE setStrokeColor NOTIFY clipChanged)
    Q_PROPERTY(double strokeWidth READ strokeWidth WRITE setStrokeWidth NOTIFY clipChanged)

    Q_PROPERTY(bool shadowEnabled READ shadowEnabled WRITE setShadowEnabled NOTIFY clipChanged)
    Q_PROPERTY(QString shadowColor READ shadowColor WRITE setShadowColor NOTIFY clipChanged)
    Q_PROPERTY(double shadowOffsetX READ shadowOffsetX WRITE setShadowOffsetX NOTIFY clipChanged)
    Q_PROPERTY(double shadowOffsetY READ shadowOffsetY WRITE setShadowOffsetY NOTIFY clipChanged)
    Q_PROPERTY(double shadowBlur READ shadowBlur WRITE setShadowBlur NOTIFY clipChanged)

    Q_PROPERTY(bool boxEnabled READ boxEnabled WRITE setBoxEnabled NOTIFY clipChanged)
    Q_PROPERTY(QString boxColor READ boxColor WRITE setBoxColor NOTIFY clipChanged)
    Q_PROPERTY(double boxOpacity READ boxOpacity WRITE setBoxOpacity NOTIFY clipChanged)
    Q_PROPERTY(double boxPaddingX READ boxPaddingX WRITE setBoxPaddingX NOTIFY clipChanged)
    Q_PROPERTY(double boxPaddingY READ boxPaddingY WRITE setBoxPaddingY NOTIFY clipChanged)
    Q_PROPERTY(double boxCornerRadius READ boxCornerRadius WRITE setBoxCornerRadius NOTIFY clipChanged)

    Q_PROPERTY(int inAnimationType READ inAnimationType WRITE setInAnimationType NOTIFY clipChanged)
    Q_PROPERTY(double inAnimationDuration READ inAnimationDuration WRITE setInAnimationDuration NOTIFY clipChanged)
    Q_PROPERTY(int outAnimationType READ outAnimationType WRITE setOutAnimationType NOTIFY clipChanged)
    Q_PROPERTY(double outAnimationDuration READ outAnimationDuration WRITE setOutAnimationDuration NOTIFY clipChanged)
    Q_PROPERTY(int loopAnimationType READ loopAnimationType WRITE setLoopAnimationType NOTIFY clipChanged)
    Q_PROPERTY(double loopAnimationDuration READ loopAnimationDuration WRITE setLoopAnimationDuration NOTIFY clipChanged)

    // Sticker (`StickerClipSource`) properties
    Q_PROPERTY(bool stickerLoop READ stickerLoop WRITE setStickerLoop NOTIFY clipChanged)
    Q_PROPERTY(double stickerPlaybackRate READ stickerPlaybackRate WRITE setStickerPlaybackRate NOTIFY clipChanged)

    // Speed, Reverse, Freeze Frame & Variable Speed Ramps (`TimeRemap`) properties
    Q_PROPERTY(bool hasSpeedControls READ hasSpeedControls NOTIFY clipChanged)
    Q_PROPERTY(bool isFreezeClip READ isFreezeClip NOTIFY clipChanged)
    Q_PROPERTY(int speedMode READ speedMode WRITE setSpeedMode NOTIFY clipChanged)
    Q_PROPERTY(bool isSpeedRamp READ isSpeedRamp NOTIFY clipChanged)
    Q_PROPERTY(double clipSpeed READ clipSpeed WRITE setClipSpeed NOTIFY clipChanged)
    Q_PROPERTY(double instantaneousSpeed READ instantaneousSpeed NOTIFY clipChanged)
    Q_PROPERTY(double playheadClipNormalizedU READ playheadClipNormalizedU NOTIFY clipChanged)
    Q_PROPERTY(bool preservePitch READ preservePitch WRITE setPreservePitch NOTIFY clipChanged)
    Q_PROPERTY(bool clipReversed READ clipReversed WRITE setClipReversed NOTIFY clipChanged)
    Q_PROPERTY(double sourceSpanSeconds READ sourceSpanSeconds NOTIFY clipChanged)
    Q_PROPERTY(double clipDurationSeconds READ clipDurationSeconds NOTIFY clipChanged)
    Q_PROPERTY(QString speedDurationSummaryText READ speedDurationSummaryText NOTIFY clipChanged)
    Q_PROPERTY(QVariantList speedRampPresets READ speedRampPresets CONSTANT)
    Q_PROPERTY(QVariantList speedRampNodes READ speedRampNodes NOTIFY clipChanged)
    Q_PROPERTY(QVariantList speedRampSamples READ speedRampSamples NOTIFY clipChanged)
    Q_PROPERTY(int selectedRampNodeIndex READ selectedRampNodeIndex NOTIFY clipChanged)

    // 1-Click Visual Filter (`EffectInstance` `cutpro.filter`) properties
    Q_PROPERTY(bool hasActiveFilter READ hasActiveFilter NOTIFY clipChanged)
    Q_PROPERTY(QString activeFilterId READ activeFilterId WRITE setActiveFilterId NOTIFY clipChanged)
    Q_PROPERTY(QString activeFilterName READ activeFilterName NOTIFY clipChanged)
    Q_PROPERTY(bool filterEnabled READ filterEnabled WRITE setFilterEnabled NOTIFY clipChanged)
    Q_PROPERTY(double filterIntensity READ filterIntensity WRITE setFilterIntensity NOTIFY clipChanged)

    // Selected Transition (`Track::transitions`) properties
    Q_PROPERTY(bool hasTransitionSelection READ hasTransitionSelection NOTIFY clipChanged)
    Q_PROPERTY(QString transitionName READ transitionName NOTIFY clipChanged)
    Q_PROPERTY(QString transitionTypeId READ transitionTypeId WRITE setTransitionTypeId NOTIFY clipChanged)
    Q_PROPERTY(double transitionDurationSeconds READ transitionDurationSeconds WRITE setTransitionDurationSeconds NOTIFY clipChanged)
    Q_PROPERTY(double transitionMaxDurationSeconds READ transitionMaxDurationSeconds NOTIFY clipChanged)
    Q_PROPERTY(double transitionHandleSafeSeconds READ transitionHandleSafeSeconds NOTIFY clipChanged)
    Q_PROPERTY(int transitionAlignment READ transitionAlignment WRITE setTransitionAlignment NOTIFY clipChanged)
    Q_PROPERTY(bool transitionIsCrossClip READ transitionIsCrossClip NOTIFY clipChanged)
    Q_PROPERTY(double transitionSoftness READ transitionSoftness WRITE setTransitionSoftness NOTIFY clipChanged)
    Q_PROPERTY(bool transitionHasHandleWarning READ transitionHasHandleWarning NOTIFY clipChanged)
    Q_PROPERTY(QString transitionHandleStatusText READ transitionHandleStatusText NOTIFY clipChanged)

    // Audio controls
    Q_PROPERTY(double gainDb READ gainDb WRITE setGainDb NOTIFY clipChanged)
    Q_PROPERTY(double pan READ pan WRITE setPan NOTIFY clipChanged)
    Q_PROPERTY(double fadeInSeconds READ fadeInSeconds WRITE setFadeInSeconds NOTIFY clipChanged)
    Q_PROPERTY(double fadeOutSeconds READ fadeOutSeconds WRITE setFadeOutSeconds NOTIFY clipChanged)
    Q_PROPERTY(bool clipMuted READ clipMuted WRITE setClipMuted NOTIFY clipChanged)

public:
    InspectorModel(ProjectController& projectController,
                   TimelineController& timelineController,
                   std::function<core::RationalTime()> playheadTimeProvider = {},
                   std::function<void(const core::RationalTime&)> seekCallback = {},
                   QObject* parent = nullptr);

    [[nodiscard]] bool hasSelection() const;
    [[nodiscard]] quint64 stateRevision() const noexcept { return stateRevision_; }
    [[nodiscard]] QString clipName() const;
    [[nodiscard]] QString clipTimingText() const;
    [[nodiscard]] bool hasVideoControls() const;
    [[nodiscard]] bool isVisualClip() const;
    [[nodiscard]] bool isTextClip() const;
    [[nodiscard]] bool isStickerClip() const;
    [[nodiscard]] bool hasAudioControls() const;

    [[nodiscard]] double posX() const;
    void setPosX(double v);

    [[nodiscard]] double posY() const;
    void setPosY(double v);

    [[nodiscard]] double scale() const;
    void setScale(double v);

    [[nodiscard]] double rotationDegrees() const;
    void setRotationDegrees(double v);

    [[nodiscard]] double opacity() const;
    void setOpacity(double v);

    [[nodiscard]] double cropLeft() const;
    void setCropLeft(double v);

    [[nodiscard]] double cropRight() const;
    void setCropRight(double v);

    [[nodiscard]] double cropTop() const;
    void setCropTop(double v);

    [[nodiscard]] double cropBottom() const;
    void setCropBottom(double v);

    // Rich Text getters & setters
    [[nodiscard]] QString textContent() const;
    void setTextContent(const QString& text);

    [[nodiscard]] QString fontFamily() const;
    void setFontFamily(const QString& family);

    [[nodiscard]] double fontSize() const;
    void setFontSize(double sizePx);

    [[nodiscard]] bool bold() const;
    void setBold(bool enabled);

    [[nodiscard]] bool italic() const;
    void setItalic(bool enabled);

    [[nodiscard]] int textAlignment() const;
    void setTextAlignment(int alignCode);

    [[nodiscard]] double letterSpacing() const;
    void setLetterSpacing(double px);

    [[nodiscard]] double lineHeight() const;
    void setLineHeight(double mult);

    [[nodiscard]] QString textFillColor() const;
    void setTextFillColor(const QString& hexColor);

    [[nodiscard]] bool strokeEnabled() const;
    void setStrokeEnabled(bool enabled);

    [[nodiscard]] QString strokeColor() const;
    void setStrokeColor(const QString& hexColor);

    [[nodiscard]] double strokeWidth() const;
    void setStrokeWidth(double widthPx);

    [[nodiscard]] bool shadowEnabled() const;
    void setShadowEnabled(bool enabled);

    [[nodiscard]] QString shadowColor() const;
    void setShadowColor(const QString& hexColor);

    [[nodiscard]] double shadowOffsetX() const;
    void setShadowOffsetX(double px);

    [[nodiscard]] double shadowOffsetY() const;
    void setShadowOffsetY(double px);

    [[nodiscard]] double shadowBlur() const;
    void setShadowBlur(double px);

    [[nodiscard]] bool boxEnabled() const;
    void setBoxEnabled(bool enabled);

    [[nodiscard]] QString boxColor() const;
    void setBoxColor(const QString& hexColor);

    [[nodiscard]] double boxOpacity() const;
    void setBoxOpacity(double alpha01);

    [[nodiscard]] double boxPaddingX() const;
    void setBoxPaddingX(double px);

    [[nodiscard]] double boxPaddingY() const;
    void setBoxPaddingY(double px);

    [[nodiscard]] double boxCornerRadius() const;
    void setBoxCornerRadius(double px);

    [[nodiscard]] int inAnimationType() const;
    void setInAnimationType(int typeCode);

    [[nodiscard]] double inAnimationDuration() const;
    void setInAnimationDuration(double sec);

    [[nodiscard]] int outAnimationType() const;
    void setOutAnimationType(int typeCode);

    [[nodiscard]] double outAnimationDuration() const;
    void setOutAnimationDuration(double sec);

    [[nodiscard]] int loopAnimationType() const;
    void setLoopAnimationType(int typeCode);

    [[nodiscard]] double loopAnimationDuration() const;
    void setLoopAnimationDuration(double sec);

    // Sticker getters & setters
    [[nodiscard]] bool stickerLoop() const;
    void setStickerLoop(bool loop);

    [[nodiscard]] double stickerPlaybackRate() const;
    void setStickerPlaybackRate(double rate);

    // Speed, Reverse, Freeze Frame & Variable Speed Ramps getters, setters & invokables
    [[nodiscard]] bool hasSpeedControls() const;
    [[nodiscard]] bool isFreezeClip() const;
    [[nodiscard]] int speedMode() const;
    void setSpeedMode(int modeCode);
    [[nodiscard]] bool isSpeedRamp() const;
    [[nodiscard]] double clipSpeed() const;
    void setClipSpeed(double rate);
    [[nodiscard]] double instantaneousSpeed() const;
    [[nodiscard]] double playheadClipNormalizedU() const;
    [[nodiscard]] bool preservePitch() const;
    void setPreservePitch(bool enabled);
    [[nodiscard]] bool clipReversed() const;
    void setClipReversed(bool reversed);
    [[nodiscard]] double sourceSpanSeconds() const;
    [[nodiscard]] double clipDurationSeconds() const;
    [[nodiscard]] QString speedDurationSummaryText() const;
    [[nodiscard]] QVariantList speedRampPresets() const;
    [[nodiscard]] QVariantList speedRampNodes() const;
    [[nodiscard]] QVariantList speedRampSamples() const;
    [[nodiscard]] int selectedRampNodeIndex() const noexcept { return selectedRampNodeIndex_; }

    Q_INVOKABLE bool applySpeedPreset(double rate);
    Q_INVOKABLE bool applySpeedRampPreset(const QString& presetId);
    Q_INVOKABLE bool resetSpeedRampToConstant(double rate = 1.0);
    Q_INVOKABLE void beginSpeedRampDrag();
    Q_INVOKABLE void endSpeedRampDrag();
    Q_INVOKABLE void selectSpeedRampNode(int index);
    Q_INVOKABLE bool updateSpeedRampNode(int index,
                                         double normalizedU,
                                         double speedMultiplier,
                                         bool coalesce = true);
    Q_INVOKABLE bool addSpeedRampNode(double normalizedU, double speedMultiplier);
    Q_INVOKABLE bool removeSpeedRampNode(int index);
    Q_INVOKABLE bool setSpeedRampNodeSmooth(int index, bool smoothBezier);
    Q_INVOKABLE void seekClipNormalizedU(double u01);

    // 1-Click Filter getters, setters & invokables
    [[nodiscard]] bool hasActiveFilter() const;
    [[nodiscard]] QString activeFilterId() const;
    void setActiveFilterId(const QString& presetId);
    [[nodiscard]] QString activeFilterName() const;
    [[nodiscard]] bool filterEnabled() const;
    void setFilterEnabled(bool enabled);
    [[nodiscard]] double filterIntensity() const;
    void setFilterIntensity(double intensity01);
    Q_INVOKABLE bool applyFilterPreset(const QString& presetId, double intensity = 1.0);
    Q_INVOKABLE bool clearFilter();

    // Transition Inspector getters, setters & invokables
    [[nodiscard]] bool hasTransitionSelection() const;
    [[nodiscard]] QString transitionName() const;
    [[nodiscard]] QString transitionTypeId() const;
    void setTransitionTypeId(const QString& typeId);
    [[nodiscard]] double transitionDurationSeconds() const;
    void setTransitionDurationSeconds(double sec);
    [[nodiscard]] double transitionMaxDurationSeconds() const;
    [[nodiscard]] double transitionHandleSafeSeconds() const;
    [[nodiscard]] int transitionAlignment() const;
    void setTransitionAlignment(int alignCode);
    [[nodiscard]] bool transitionIsCrossClip() const;
    [[nodiscard]] double transitionSoftness() const;
    void setTransitionSoftness(double softness);
    [[nodiscard]] bool transitionHasHandleWarning() const;
    [[nodiscard]] QString transitionHandleStatusText() const;
    Q_INVOKABLE bool removeTransition();

    // Audio getters & setters
    [[nodiscard]] double gainDb() const;
    void setGainDb(double v);

    [[nodiscard]] double pan() const;
    void setPan(double v);

    [[nodiscard]] double fadeInSeconds() const;
    void setFadeInSeconds(double v);

    [[nodiscard]] double fadeOutSeconds() const;
    void setFadeOutSeconds(double v);

    [[nodiscard]] bool clipMuted() const;
    void setClipMuted(bool muted);

    Q_INVOKABLE void resetTransform();

    // Keyframe diamond & prev/next navigation controls across all 12 animatable channels (Step 4.2)
    void notifyPlayheadMoved();
    Q_INVOKABLE bool isChannelAnimated(int channelId) const;
    Q_INVOKABLE bool isChannelAtKeyframe(int channelId) const;
    Q_INVOKABLE bool hasPrevChannelKeyframe(int channelId) const;
    Q_INVOKABLE bool hasNextChannelKeyframe(int channelId) const;
    Q_INVOKABLE bool toggleChannelKeyframe(int channelId);
    Q_INVOKABLE bool toggleUniformScaleKeyframe();
    Q_INVOKABLE bool seekPrevChannelKeyframe(int channelId);
    Q_INVOKABLE bool seekNextChannelKeyframe(int channelId);

    // Interactive Viewport Gizmo methods (`ViewportGizmoMapper` bridge)
    Q_INVOKABLE void beginGizmoInteraction();
    Q_INVOKABLE QVariantMap computeViewportGizmo(double viewportW,
                                                 double viewportH,
                                                 double marginPx = 12.0) const;
    Q_INVOKABLE int hitTestViewportGizmo(double vx,
                                         double vy,
                                         double viewportW,
                                         double viewportH,
                                         double marginPx = 12.0) const;
    Q_INVOKABLE void applyGizmoDragMove(double initialPosX,
                                        double initialPosY,
                                        double startVx,
                                        double startVy,
                                        double curVx,
                                        double curVy,
                                        double viewportW,
                                        double viewportH,
                                        double marginPx = 12.0);
    Q_INVOKABLE void applyGizmoDragScale(double initialScale,
                                         double anchorVx,
                                         double anchorVy,
                                         double startVx,
                                         double startVy,
                                         double curVx,
                                         double curVy);
    Q_INVOKABLE void applyGizmoDragRotate(double initialRotDeg,
                                          double anchorVx,
                                          double anchorVy,
                                          double startVx,
                                          double startVy,
                                          double curVx,
                                          double curVy);

Q_SIGNALS:
    void clipChanged();

private:
    struct SelectedClipContext {
        const core::Track* track = nullptr;
        const core::Clip* clip = nullptr;
    };

    struct SelectedTransitionContext {
        const core::Track* track = nullptr;
        const core::Transition* transition = nullptr;
    };

    [[nodiscard]] SelectedClipContext findSelected() const;
    [[nodiscard]] SelectedTransitionContext findSelectedTransition() const;
    bool commitTransitionMutation(const std::string& mergeKey,
                                  const std::function<void(core::Transition&)>& mutator);
    [[nodiscard]] core::Vec2 computeSelectedBaseNormSize(const core::Clip& clip) const;
    [[nodiscard]] core::RationalTime currentClipLocalTime(const core::Clip& clip) const;
    bool commitClipMutation(const std::string& mergeKey,
                            const std::string& desc,
                            const std::function<void(core::Clip&)>& mutator);

    ProjectController& projectController_;
    TimelineController& timelineController_;
    std::function<core::RationalTime()> playheadProvider_;
    std::function<void(const core::RationalTime&)> seekCallback_;
    std::uint64_t gizmoInteractionEpoch_ = 1;
    std::uint64_t speedRampDragEpoch_ = 1;
    int selectedRampNodeIndex_ = 1;
    quint64 stateRevision_ = 1;
};

} // namespace cutpro::app
