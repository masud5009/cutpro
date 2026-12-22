#pragma once

#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"

#include <QObject>
#include <QString>

#include <functional>

namespace cutpro::app {

// Basic Inspector ViewModel bound to the currently selected timeline clip.
// Applies Transform2D, Crop, Opacity, and Audio Gain/Pan/Fade/Mute changes via coalescing
// `ModifyClipPropertiesCommand` instances so continuous slider drags merge into one Undo step.
class InspectorModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY clipChanged)
    Q_PROPERTY(QString clipName READ clipName NOTIFY clipChanged)
    Q_PROPERTY(QString clipTimingText READ clipTimingText NOTIFY clipChanged)
    Q_PROPERTY(bool hasVideoControls READ hasVideoControls NOTIFY clipChanged)

    Q_PROPERTY(double posX READ posX WRITE setPosX NOTIFY clipChanged)
    Q_PROPERTY(double posY READ posY WRITE setPosY NOTIFY clipChanged)
    Q_PROPERTY(double scale READ scale WRITE setScale NOTIFY clipChanged)
    Q_PROPERTY(double rotationDegrees READ rotationDegrees WRITE setRotationDegrees NOTIFY clipChanged)
    Q_PROPERTY(double opacity READ opacity WRITE setOpacity NOTIFY clipChanged)
    Q_PROPERTY(double cropLeft READ cropLeft WRITE setCropLeft NOTIFY clipChanged)
    Q_PROPERTY(double cropRight READ cropRight WRITE setCropRight NOTIFY clipChanged)
    Q_PROPERTY(double cropTop READ cropTop WRITE setCropTop NOTIFY clipChanged)
    Q_PROPERTY(double cropBottom READ cropBottom WRITE setCropBottom NOTIFY clipChanged)

    Q_PROPERTY(double gainDb READ gainDb WRITE setGainDb NOTIFY clipChanged)
    Q_PROPERTY(double pan READ pan WRITE setPan NOTIFY clipChanged)
    Q_PROPERTY(double fadeInSeconds READ fadeInSeconds WRITE setFadeInSeconds NOTIFY clipChanged)
    Q_PROPERTY(double fadeOutSeconds READ fadeOutSeconds WRITE setFadeOutSeconds NOTIFY clipChanged)
    Q_PROPERTY(bool clipMuted READ clipMuted WRITE setClipMuted NOTIFY clipChanged)

public:
    InspectorModel(ProjectController& projectController,
                   TimelineController& timelineController,
                   QObject* parent = nullptr);

    [[nodiscard]] bool hasSelection() const;
    [[nodiscard]] QString clipName() const;
    [[nodiscard]] QString clipTimingText() const;
    [[nodiscard]] bool hasVideoControls() const;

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

Q_SIGNALS:
    void clipChanged();

private:
    struct SelectedClipContext {
        const core::Track* track = nullptr;
        const core::Clip* clip = nullptr;
    };

    [[nodiscard]] SelectedClipContext findSelected() const;
    bool commitClipMutation(const std::string& mergeKey,
                            const std::string& desc,
                            const std::function<void(core::Clip&)>& mutator);

    ProjectController& projectController_;
    TimelineController& timelineController_;
};

} // namespace cutpro::app
