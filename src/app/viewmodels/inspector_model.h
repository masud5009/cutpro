#pragma once

#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"

#include <cutpro/core/math/auto_color_correction.h>
#include <cutpro/core/model/clip_animation.h>
#include <cutpro/core/model/text_preset.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <optional>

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
    Q_PROPERTY(bool isAdjustmentClip READ isAdjustmentClip NOTIFY clipChanged)
    Q_PROPERTY(bool isNestedClip READ isNestedClip NOTIFY clipChanged)
    Q_PROPERTY(QString nestedSequenceId READ nestedSequenceId NOTIFY clipChanged)
    Q_PROPERTY(bool isTextClip READ isTextClip NOTIFY clipChanged)
    Q_PROPERTY(bool isStickerClip READ isStickerClip NOTIFY clipChanged)
    Q_PROPERTY(bool hasAudioControls READ hasAudioControls NOTIFY clipChanged)

    // Premiere Pro 26-Mode Blend Mode (`BlendMode`)
    Q_PROPERTY(QVariantList blendModes READ blendModes CONSTANT)
    Q_PROPERTY(int blendMode READ blendMode WRITE setBlendMode NOTIFY clipChanged)
    Q_PROPERTY(QString blendModeName READ blendModeName NOTIFY clipChanged)

    // Spatial Transform2D, 3D Perspective, Flip & Crop
    Q_PROPERTY(double posX READ posX WRITE setPosX NOTIFY clipChanged)
    Q_PROPERTY(double posY READ posY WRITE setPosY NOTIFY clipChanged)
    Q_PROPERTY(double scale READ scale WRITE setScale NOTIFY clipChanged)
    Q_PROPERTY(double rotationDegrees READ rotationDegrees WRITE setRotationDegrees NOTIFY clipChanged)
    Q_PROPERTY(double rotateXDegrees READ rotateXDegrees WRITE setRotateXDegrees NOTIFY clipChanged)
    Q_PROPERTY(double rotateYDegrees READ rotateYDegrees WRITE setRotateYDegrees NOTIFY clipChanged)
    Q_PROPERTY(double perspectiveStrength READ perspectiveStrength WRITE setPerspectiveStrength NOTIFY clipChanged)
    Q_PROPERTY(double zDepthOffset READ zDepthOffset WRITE setZDepthOffset NOTIFY clipChanged)
    Q_PROPERTY(bool has3DPerspective READ has3DPerspective NOTIFY clipChanged)
    Q_PROPERTY(bool flipHorizontal READ flipHorizontal WRITE setFlipHorizontal NOTIFY clipChanged)
    Q_PROPERTY(bool flipVertical READ flipVertical WRITE setFlipVertical NOTIFY clipChanged)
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
    // Title design fields of the selected text clip, edited with `setTextDesign(key, value)`: outline*,
    // gradient*, extrude*, second*, accent*, unit* and highlight*
    Q_PROPERTY(QVariantMap textDesign READ textDesign NOTIFY clipChanged)
    Q_PROPERTY(bool isCaptionCue READ isCaptionCue NOTIFY clipChanged)
    Q_PROPERTY(bool textFontMissing READ textFontMissing NOTIFY clipChanged)
    Q_PROPERTY(double boxCornerRadius READ boxCornerRadius WRITE setBoxCornerRadius NOTIFY clipChanged)

    // Universal Clip Animations (`ClipAnimationSettings`: In / Out / Combo + Intensity)
    Q_PROPERTY(QVariantList inOutAnimationPresets READ inOutAnimationPresets NOTIFY clipChanged)
    Q_PROPERTY(QVariantList comboAnimationPresets READ comboAnimationPresets CONSTANT)
    Q_PROPERTY(bool hasActiveClipAnimation READ hasActiveClipAnimation NOTIFY clipChanged)
    Q_PROPERTY(int inAnimationType READ inAnimationType WRITE setInAnimationType NOTIFY clipChanged)
    Q_PROPERTY(double inAnimationDuration READ inAnimationDuration WRITE setInAnimationDuration NOTIFY clipChanged)
    Q_PROPERTY(double inAnimationIntensity READ inAnimationIntensity WRITE setInAnimationIntensity NOTIFY clipChanged)
    Q_PROPERTY(int outAnimationType READ outAnimationType WRITE setOutAnimationType NOTIFY clipChanged)
    Q_PROPERTY(double outAnimationDuration READ outAnimationDuration WRITE setOutAnimationDuration NOTIFY clipChanged)
    Q_PROPERTY(double outAnimationIntensity READ outAnimationIntensity WRITE setOutAnimationIntensity NOTIFY clipChanged)
    Q_PROPERTY(int loopAnimationType READ loopAnimationType WRITE setLoopAnimationType NOTIFY clipChanged)
    Q_PROPERTY(double loopAnimationDuration READ loopAnimationDuration WRITE setLoopAnimationDuration NOTIFY clipChanged)
    Q_PROPERTY(double loopAnimationIntensity READ loopAnimationIntensity WRITE setLoopAnimationIntensity NOTIFY clipChanged)

    // Custom Curved Spatial Motion Path (`PositionX` + `PositionY` Bezier trajectory)
    Q_PROPERTY(bool showMotionPath READ showMotionPath WRITE setShowMotionPath NOTIFY motionPathChanged)
    Q_PROPERTY(int motionPathWaypointCount READ motionPathWaypointCount NOTIFY clipChanged)
    Q_PROPERTY(bool hasMotionPath READ hasMotionPath NOTIFY clipChanged)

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
    Q_PROPERTY(int frameBlendMode READ frameBlendMode WRITE setFrameBlendMode NOTIFY clipChanged)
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

    // Pro VFX: Chroma Key (`cutpro.chroma_key`) & Motion Blur (`cutpro.motion_blur`)
    Q_PROPERTY(bool canApplyChromaKey READ canApplyChromaKey NOTIFY clipChanged)
    Q_PROPERTY(bool chromaKeyEnabled READ chromaKeyEnabled WRITE setChromaKeyEnabled NOTIFY clipChanged)
    Q_PROPERTY(QString chromaKeyColor READ chromaKeyColor WRITE setChromaKeyColor NOTIFY clipChanged)
    Q_PROPERTY(double chromaKeySimilarity READ chromaKeySimilarity WRITE setChromaKeySimilarity NOTIFY clipChanged)
    Q_PROPERTY(double chromaKeySmoothness READ chromaKeySmoothness WRITE setChromaKeySmoothness NOTIFY clipChanged)
    Q_PROPERTY(double chromaKeySpill READ chromaKeySpill WRITE setChromaKeySpill NOTIFY clipChanged)
    Q_PROPERTY(double chromaKeyFeather READ chromaKeyFeather WRITE setChromaKeyFeather NOTIFY clipChanged)

    Q_PROPERTY(bool motionBlurEnabled READ motionBlurEnabled WRITE setMotionBlurEnabled NOTIFY clipChanged)
    Q_PROPERTY(double motionBlurShutterAngle READ motionBlurShutterAngle WRITE setMotionBlurShutterAngle NOTIFY clipChanged)
    Q_PROPERTY(int motionBlurSamples READ motionBlurSamples WRITE setMotionBlurSamples NOTIFY clipChanged)

    // Camera Log Input Color (`Clip::inputColor`: per-clip override, exposure EV & compare switch)
    Q_PROPERTY(bool hasInputColorControls READ hasInputColorControls NOTIFY clipChanged)
    Q_PROPERTY(int inputColorClipCount READ inputColorClipCount NOTIFY clipChanged)
    Q_PROPERTY(QVariantList clipInputColorProfiles READ clipInputColorProfiles NOTIFY clipChanged)
    Q_PROPERTY(QString clipInputColorChoice READ clipInputColorChoice WRITE setClipInputColorChoice NOTIFY clipChanged)
    Q_PROPERTY(QString clipInputColorSummary READ clipInputColorSummary NOTIFY clipChanged)
    Q_PROPERTY(bool clipInputColorHasLog READ clipInputColorHasLog NOTIFY clipChanged)
    Q_PROPERTY(bool clipInputColorEnabled READ clipInputColorEnabled WRITE setClipInputColorEnabled NOTIFY clipChanged)
    Q_PROPERTY(double clipInputColorExposureEv READ clipInputColorExposureEv WRITE setClipInputColorExposureEv NOTIFY clipChanged)
    Q_PROPERTY(bool hasCustomClipInputColor READ hasCustomClipInputColor NOTIFY clipChanged)

    // Color Grading Suite (`ColorGrade`: Basic, Sharpen, Wheels, Curves, HSL Secondary, `.cube` LUT)
    Q_PROPERTY(bool hasColorGradeControls READ hasColorGradeControls NOTIFY clipChanged)
    Q_PROPERTY(bool colorGradeEnabled READ colorGradeEnabled WRITE setColorGradeEnabled NOTIFY clipChanged)
    Q_PROPERTY(bool hasActiveColorGrade READ hasActiveColorGrade NOTIFY clipChanged)
    Q_PROPERTY(double cgExposure READ cgExposure WRITE setCgExposure NOTIFY clipChanged)
    Q_PROPERTY(double cgContrast READ cgContrast WRITE setCgContrast NOTIFY clipChanged)
    Q_PROPERTY(double cgHighlights READ cgHighlights WRITE setCgHighlights NOTIFY clipChanged)
    Q_PROPERTY(double cgShadows READ cgShadows WRITE setCgShadows NOTIFY clipChanged)
    Q_PROPERTY(double cgWhites READ cgWhites WRITE setCgWhites NOTIFY clipChanged)
    Q_PROPERTY(double cgBlacks READ cgBlacks WRITE setCgBlacks NOTIFY clipChanged)
    Q_PROPERTY(double cgTemperature READ cgTemperature WRITE setCgTemperature NOTIFY clipChanged)
    Q_PROPERTY(double cgTint READ cgTint WRITE setCgTint NOTIFY clipChanged)
    Q_PROPERTY(double cgSaturation READ cgSaturation WRITE setCgSaturation NOTIFY clipChanged)
    Q_PROPERTY(double cgVibrance READ cgVibrance WRITE setCgVibrance NOTIFY clipChanged)
    Q_PROPERTY(double cgSharpen READ cgSharpen WRITE setCgSharpen NOTIFY clipChanged)
    Q_PROPERTY(bool hasHslSecondary READ hasHslSecondary NOTIFY clipChanged)
    Q_PROPERTY(bool autoColorAvailable READ autoColorAvailable NOTIFY clipChanged)
    Q_PROPERTY(bool autoColorBusy READ autoColorBusy NOTIFY clipChanged)
    Q_PROPERTY(QString autoColorStatus READ autoColorStatus NOTIFY clipChanged)
    Q_PROPERTY(double cgWheelLumaMix READ cgWheelLumaMix WRITE setCgWheelLumaMix NOTIFY clipChanged)
    Q_PROPERTY(int activeColorCurve READ activeColorCurve WRITE setActiveColorCurve NOTIFY clipChanged)
    Q_PROPERTY(QVariantList colorCurvePoints READ colorCurvePoints NOTIFY clipChanged)
    Q_PROPERTY(QVariantList colorCurveSamples READ colorCurveSamples NOTIFY clipChanged)
    Q_PROPERTY(bool cgLutEnabled READ cgLutEnabled WRITE setCgLutEnabled NOTIFY clipChanged)
    Q_PROPERTY(QString cgLutPath READ cgLutPath NOTIFY clipChanged)
    Q_PROPERTY(QString cgLutFileName READ cgLutFileName NOTIFY clipChanged)
    Q_PROPERTY(double cgLutIntensity READ cgLutIntensity WRITE setCgLutIntensity NOTIFY clipChanged)
    Q_PROPERTY(QString cgLutErrorText READ cgLutErrorText NOTIFY clipChanged)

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
    // Which controls the selected type reads: `{softness, direction, blurLabel, zoomLabel,
    // invertLabel, lumaMatte}` plus the type's own defaults (`default*`) for slider resets
    Q_PROPERTY(QVariantMap transitionControls READ transitionControls NOTIFY clipChanged)
    Q_PROPERTY(QStringList transitionEasingNames READ transitionEasingNames CONSTANT)
    Q_PROPERTY(QString transitionEasing READ transitionEasing WRITE setTransitionEasing NOTIFY clipChanged)
    Q_PROPERTY(double transitionBlurRadius READ transitionBlurRadius WRITE setTransitionBlurRadius NOTIFY clipChanged)
    Q_PROPERTY(double transitionZoomFactor READ transitionZoomFactor WRITE setTransitionZoomFactor NOTIFY clipChanged)
    Q_PROPERTY(double transitionDirectionAngle READ transitionDirectionAngle WRITE setTransitionDirectionAngle NOTIFY clipChanged)
    Q_PROPERTY(bool transitionInvert READ transitionInvert WRITE setTransitionInvert NOTIFY clipChanged)
    Q_PROPERTY(QString transitionTintColor READ transitionTintColor WRITE setTransitionTintColor NOTIFY clipChanged)
    Q_PROPERTY(double transitionTintStrength READ transitionTintStrength WRITE setTransitionTintStrength NOTIFY clipChanged)
    Q_PROPERTY(QUrl transitionMatteUrl READ transitionMatteUrl NOTIFY clipChanged)
    Q_PROPERTY(QString transitionMatteName READ transitionMatteName NOTIFY clipChanged)
    Q_PROPERTY(QString transitionMatteError READ transitionMatteError NOTIFY clipChanged)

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
                   std::function<void(const core::RationalTime&, double)> previewCallback = {},
                   QObject* parent = nullptr);

    [[nodiscard]] bool hasSelection() const;
    [[nodiscard]] quint64 stateRevision() const noexcept { return stateRevision_; }
    [[nodiscard]] QString clipName() const;
    [[nodiscard]] QString clipTimingText() const;
    [[nodiscard]] bool hasVideoControls() const;
    [[nodiscard]] bool isVisualClip() const;
    [[nodiscard]] bool isAdjustmentClip() const;
    [[nodiscard]] bool isNestedClip() const;
    [[nodiscard]] QString nestedSequenceId() const;
    [[nodiscard]] bool isTextClip() const;
    [[nodiscard]] bool isStickerClip() const;
    [[nodiscard]] bool hasAudioControls() const;

    [[nodiscard]] QVariantList blendModes() const;
    [[nodiscard]] int blendMode() const;
    void setBlendMode(int modeCode);
    [[nodiscard]] QString blendModeName() const;
    Q_INVOKABLE bool openSelectedNestedSequence();

    [[nodiscard]] double posX() const;
    void setPosX(double v);

    [[nodiscard]] double posY() const;
    void setPosY(double v);

    [[nodiscard]] double scale() const;
    void setScale(double v);

    [[nodiscard]] double rotationDegrees() const;
    void setRotationDegrees(double v);

    [[nodiscard]] double rotateXDegrees() const;
    void setRotateXDegrees(double v);

    [[nodiscard]] double rotateYDegrees() const;
    void setRotateYDegrees(double v);

    [[nodiscard]] double perspectiveStrength() const;
    void setPerspectiveStrength(double v);

    [[nodiscard]] double zDepthOffset() const;
    void setZDepthOffset(double v);

    [[nodiscard]] bool has3DPerspective() const;
    Q_INVOKABLE bool reset3DTransform();
    Q_INVOKABLE bool applyQuick3DPreset(const QString& presetId);

    [[nodiscard]] bool flipHorizontal() const;
    void setFlipHorizontal(bool enabled);
    Q_INVOKABLE void toggleFlipHorizontal();

    [[nodiscard]] bool flipVertical() const;
    void setFlipVertical(bool enabled);
    Q_INVOKABLE void toggleFlipVertical();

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
    [[nodiscard]] QVariantMap textDesign() const;
    // False for an unknown key, no text clip, or no change.
    Q_INVOKABLE bool setTextDesign(const QString& key, const QVariant& value);
    [[nodiscard]] bool isCaptionCue() const;
    [[nodiscard]] bool textFontMissing() const;
    bool applyTextPreset(const core::TextPreset& preset);
    [[nodiscard]] core::Result<core::TextPreset> textPresetFromSelection(const QString& name) const;
    void notifyFontsChanged() { Q_EMIT clipChanged(); }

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

    [[nodiscard]] QVariantList inOutAnimationPresets() const;
    [[nodiscard]] QVariantList comboAnimationPresets() const;
    [[nodiscard]] bool hasActiveClipAnimation() const;

    [[nodiscard]] int inAnimationType() const;
    void setInAnimationType(int typeCode);

    [[nodiscard]] double inAnimationDuration() const;
    void setInAnimationDuration(double sec);

    [[nodiscard]] double inAnimationIntensity() const;
    void setInAnimationIntensity(double intensity01);

    [[nodiscard]] int outAnimationType() const;
    void setOutAnimationType(int typeCode);

    [[nodiscard]] double outAnimationDuration() const;
    void setOutAnimationDuration(double sec);

    [[nodiscard]] double outAnimationIntensity() const;
    void setOutAnimationIntensity(double intensity01);

    [[nodiscard]] int loopAnimationType() const;
    void setLoopAnimationType(int typeCode);

    [[nodiscard]] double loopAnimationDuration() const;
    void setLoopAnimationDuration(double sec);

    [[nodiscard]] double loopAnimationIntensity() const;
    void setLoopAnimationIntensity(double intensity01);

    Q_INVOKABLE void beginAnimDrag();
    Q_INVOKABLE void endAnimDrag();
    Q_INVOKABLE bool resetClipAnimations();

    // Custom Spatial Motion Path Viewport methods
    [[nodiscard]] bool showMotionPath() const noexcept { return showMotionPath_; }
    void setShowMotionPath(bool show);
    [[nodiscard]] int motionPathWaypointCount() const;
    [[nodiscard]] bool hasMotionPath() const;
    Q_INVOKABLE bool addMotionPathWaypointAtPlayhead();
    Q_INVOKABLE QVariantMap computeViewportMotionPath(double viewportW,
                                                      double viewportH,
                                                      double marginPx = 16.0) const;
    Q_INVOKABLE int hitTestMotionPathWaypoint(double vx,
                                              double vy,
                                              double viewportW,
                                              double viewportH,
                                              double marginPx = 16.0) const;
    Q_INVOKABLE bool dragMotionPathWaypoint(int waypointIndex,
                                            double vx,
                                            double vy,
                                            double viewportW,
                                            double viewportH,
                                            double marginPx = 16.0);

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
    [[nodiscard]] int frameBlendMode() const;
    void setFrameBlendMode(int modeCode);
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

    // Chroma Key & Motion Blur getters, setters & invokables
    [[nodiscard]] bool canApplyChromaKey() const;
    [[nodiscard]] bool chromaKeyEnabled() const;
    void setChromaKeyEnabled(bool enabled);
    [[nodiscard]] QString chromaKeyColor() const;
    void setChromaKeyColor(const QString& hexColor);
    [[nodiscard]] double chromaKeySimilarity() const;
    void setChromaKeySimilarity(double v);
    [[nodiscard]] double chromaKeySmoothness() const;
    void setChromaKeySmoothness(double v);
    [[nodiscard]] double chromaKeySpill() const;
    void setChromaKeySpill(double v);
    [[nodiscard]] double chromaKeyFeather() const;
    void setChromaKeyFeather(double v);
    Q_INVOKABLE bool resetChromaKey();

    [[nodiscard]] bool motionBlurEnabled() const;
    void setMotionBlurEnabled(bool enabled);
    [[nodiscard]] double motionBlurShutterAngle() const;
    void setMotionBlurShutterAngle(double degrees);
    [[nodiscard]] int motionBlurSamples() const;
    void setMotionBlurSamples(int samples);

    // Camera Log Input Color getters, setters & invokables (Part 4B)
    [[nodiscard]] bool hasInputColorControls() const;
    [[nodiscard]] int inputColorClipCount() const;
    [[nodiscard]] QVariantList clipInputColorProfiles() const;
    [[nodiscard]] QString clipInputColorChoice() const;
    void setClipInputColorChoice(const QString& choiceId);
    [[nodiscard]] QString clipInputColorSummary() const;
    [[nodiscard]] bool clipInputColorHasLog() const;
    [[nodiscard]] bool clipInputColorEnabled() const;
    void setClipInputColorEnabled(bool enabled);
    [[nodiscard]] double clipInputColorExposureEv() const;
    void setClipInputColorExposureEv(double ev);
    [[nodiscard]] bool hasCustomClipInputColor() const;
    Q_INVOKABLE void beginInputColorDrag();
    Q_INVOKABLE void endInputColorDrag();
    Q_INVOKABLE bool resetClipInputColor();

    // Color Grading Suite getters, setters & invokables (Step 4.4)
    [[nodiscard]] bool hasColorGradeControls() const;
    [[nodiscard]] bool colorGradeEnabled() const;
    void setColorGradeEnabled(bool enabled);
    [[nodiscard]] bool hasActiveColorGrade() const;

    [[nodiscard]] double cgExposure() const;
    void setCgExposure(double v);
    [[nodiscard]] double cgContrast() const;
    void setCgContrast(double v);
    [[nodiscard]] double cgHighlights() const;
    void setCgHighlights(double v);
    [[nodiscard]] double cgShadows() const;
    void setCgShadows(double v);
    [[nodiscard]] double cgWhites() const;
    void setCgWhites(double v);
    [[nodiscard]] double cgBlacks() const;
    void setCgBlacks(double v);
    [[nodiscard]] double cgTemperature() const;
    void setCgTemperature(double v);
    [[nodiscard]] double cgTint() const;
    void setCgTint(double v);
    [[nodiscard]] double cgSaturation() const;
    void setCgSaturation(double v);
    [[nodiscard]] double cgVibrance() const;
    void setCgVibrance(double v);

    [[nodiscard]] double cgSharpen() const;
    void setCgSharpen(double amount01);

    // HSL Secondary: `rangeIndex` follows `core::HslColorRange` (0 = Red .. 7 = Magenta),
    // `component` is 0 = hue, 1 = saturation, 2 = lightness, values are `[-1, +1]`.
    [[nodiscard]] bool hasHslSecondary() const;
    Q_INVOKABLE QVariantMap hslRangeState(int rangeIndex) const;
    Q_INVOKABLE bool setHslRangeValue(int rangeIndex, int component, double value);
    Q_INVOKABLE bool resetHslRange(int rangeIndex);
    Q_INVOKABLE bool resetHslSecondary();

    // Auto Color: analyses the clip's own source frame at the playhead on a worker thread, then
    // sets exposure, contrast, and temperature as one undo step.
    [[nodiscard]] bool autoColorAvailable() const;
    [[nodiscard]] bool autoColorBusy() const noexcept { return autoColorBusy_; }
    [[nodiscard]] QString autoColorStatus() const;
    Q_INVOKABLE bool applyAutoColor();

    [[nodiscard]] double cgWheelLumaMix() const;
    void setCgWheelLumaMix(double v);
    Q_INVOKABLE QVariantMap colorWheelState(int wheelIndex) const;
    Q_INVOKABLE bool setColorWheelDisc(int wheelIndex,
                                       double dx,
                                       double dy,
                                       bool coalesce = true);
    Q_INVOKABLE bool setColorWheelLuma(int wheelIndex,
                                       double luma,
                                       bool coalesce = true);
    Q_INVOKABLE bool resetColorWheel(int wheelIndex);

    [[nodiscard]] int activeColorCurve() const noexcept { return activeColorCurve_; }
    void setActiveColorCurve(int curveIndex);
    [[nodiscard]] QVariantList colorCurvePoints() const;
    [[nodiscard]] QVariantList colorCurveSamples() const;
    Q_INVOKABLE bool updateColorCurvePoint(int pointIndex,
                                           double x,
                                           double y,
                                           bool coalesce = true);
    Q_INVOKABLE bool addColorCurvePoint(double x, double y);
    Q_INVOKABLE bool removeColorCurvePoint(int pointIndex);
    Q_INVOKABLE bool resetActiveColorCurve();
    Q_INVOKABLE bool resetAllColorCurves();

    [[nodiscard]] bool cgLutEnabled() const;
    void setCgLutEnabled(bool enabled);
    [[nodiscard]] QString cgLutPath() const;
    [[nodiscard]] QString cgLutFileName() const;
    [[nodiscard]] double cgLutIntensity() const;
    void setCgLutIntensity(double intensity01);
    [[nodiscard]] QString cgLutErrorText() const { return cgLutErrorText_; }
    Q_INVOKABLE bool loadCubeLutFile(const QString& filePath);
    Q_INVOKABLE bool loadCubeLutUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool clearCubeLut();

    Q_INVOKABLE void beginColorGradeDrag();
    Q_INVOKABLE void endColorGradeDrag();
    Q_INVOKABLE bool resetColorGrade();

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
    [[nodiscard]] QVariantMap transitionControls() const;
    [[nodiscard]] QStringList transitionEasingNames() const;
    [[nodiscard]] QString transitionEasing() const;
    void setTransitionEasing(const QString& easingName);
    [[nodiscard]] double transitionBlurRadius() const;
    void setTransitionBlurRadius(double radius);
    [[nodiscard]] double transitionZoomFactor() const;
    void setTransitionZoomFactor(double zoom);
    [[nodiscard]] double transitionDirectionAngle() const;
    void setTransitionDirectionAngle(double degrees);
    [[nodiscard]] bool transitionInvert() const;
    void setTransitionInvert(bool invert);
    [[nodiscard]] QString transitionTintColor() const;
    void setTransitionTintColor(const QString& hexColor);
    [[nodiscard]] double transitionTintStrength() const;
    void setTransitionTintStrength(double strength);
    [[nodiscard]] QUrl transitionMatteUrl() const;
    [[nodiscard]] QString transitionMatteName() const;
    [[nodiscard]] QString transitionMatteError() const { return transitionMatteError_; }
    // Decodes the image on a background thread, then assigns it to the transition selected now.
    Q_INVOKABLE bool loadTransitionMatteUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool clearTransitionMatte();
    // Bracket a slider drag so each drag is its own undo step
    Q_INVOKABLE void beginTransitionDrag();
    Q_INVOKABLE void endTransitionDrag();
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
    void motionPathChanged();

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
    [[nodiscard]] SelectedClipContext findClip(const core::ClipId& clipId) const;
    [[nodiscard]] SelectedTransitionContext findSelectedTransition() const;
    // `mergeKey` names the edited parameter; transition id and drag epoch are added to it.
    bool commitTransitionMutation(const std::string& mergeKey,
                                  const std::function<void(core::Transition&)>& mutator);
    [[nodiscard]] core::Vec2 computeSelectedBaseNormSize(const core::Clip& clip) const;
    [[nodiscard]] core::RationalTime currentClipLocalTime(const core::Clip& clip) const;
    [[nodiscard]] core::ClipAnimationSettings effectiveClipAnimation(
        const core::Clip& clip) const noexcept;
    enum class AnimationPreviewSlot { In, Out, Combo, TextUnit };
    struct AnimationPreviewRange {
        core::RationalTime start{};
        double durationSeconds = 0.0;
    };
    [[nodiscard]] std::optional<AnimationPreviewRange> animationPreviewRange(
        const core::Clip& clip, AnimationPreviewSlot slot) const;
    void previewSelectedAnimation(AnimationPreviewSlot slot);
    bool commitClipAnimationMutation(
        const std::string& mergeKey,
        const std::string& desc,
        const std::function<void(core::ClipAnimationSettings&)>& mutator);
    bool commitClipMutation(const std::string& mergeKey,
                            const std::string& desc,
                            const std::function<void(core::Clip&)>& mutator);
    [[nodiscard]] std::vector<SelectedClipContext> findSelectedInputColorClips() const;
    bool commitColorGradeMutation(const std::string& mergeKey,
                                  const std::string& desc,
                                  const std::function<void(core::ColorGrade&)>& mutator);
    void finishAutoColor(const core::SequenceId& sequenceId,
                         const core::ClipId& clipId,
                         const core::AssetId& assetId,
                         const core::AutoColorCorrection& correction,
                         const QString& error);

    ProjectController& projectController_;
    TimelineController& timelineController_;
    std::function<core::RationalTime()> playheadProvider_;
    std::function<void(const core::RationalTime&)> seekCallback_;
    std::function<void(const core::RationalTime&, double)> previewCallback_;
    std::uint64_t gizmoInteractionEpoch_ = 1;
    std::uint64_t animDragEpoch_ = 1;
    std::uint64_t speedRampDragEpoch_ = 1;
    std::uint64_t colorGradeDragEpoch_ = 1;
    std::uint64_t inputColorDragEpoch_ = 1;
    std::uint64_t transitionDragEpoch_ = 1;
    QString transitionMatteError_;
    int selectedRampNodeIndex_ = 1;
    int activeColorCurve_ = 0;
    bool showMotionPath_ = false;
    QString cgLutErrorText_;
    bool autoColorBusy_ = false;
    core::ClipId autoColorStatusClipId_;
    QString autoColorStatus_;
    quint64 stateRevision_ = 1;
};

} // namespace cutpro::app
