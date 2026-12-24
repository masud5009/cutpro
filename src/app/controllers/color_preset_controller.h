#pragma once

#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"

#include <cutpro/core/model/color_preset.h>

#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QUrl>
#include <QVariantList>

#include <filesystem>
#include <functional>
#include <vector>

namespace cutpro::app {

// Looks for the Color tab: the built-in ones and the user's `.cpcolor` library in
// `<appData>/color_presets`. All file work runs on one worker thread, in order.
class ColorPresetController : public QObject {
    Q_OBJECT

    // Cards: `{id, name, revision}`. The id of a user preset is `custom:<file stem>`; the revision is
    // new after each change of the library, so that no picture of an older preset is reused.
    Q_PROPERTY(QVariantList builtInPresets READ builtInPresets CONSTANT)
    Q_PROPERTY(QVariantList customPresets READ customPresets NOTIFY presetsChanged)
    // The preset that the selected clip looks like right now, or empty
    Q_PROPERTY(QString activePresetId READ activePresetId NOTIFY activePresetChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    ColorPresetController(ProjectController& projectController,
                          TimelineController& timelineController,
                          std::function<core::RationalTime()> playhead,
                          QObject* parent = nullptr);
    ~ColorPresetController() override;

    [[nodiscard]] QVariantList builtInPresets() const;
    [[nodiscard]] QVariantList customPresets() const;
    [[nodiscard]] QString activePresetId() const { return activePresetId_; }
    [[nodiscard]] bool busy() const noexcept { return pendingJobs_ > 0; }
    [[nodiscard]] QString statusText() const { return statusText_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

    [[nodiscard]] std::filesystem::path userPresetsDirectory() const;
    // The user's presets with the ids of their cards
    [[nodiscard]] std::vector<core::ColorPreset> presetsForPreview() const;

    // Replaces the grade of every selected clip that has a picture, as one undo step.
    Q_INVOKABLE bool apply(const QString& presetId);

    // These return false at once when there is nothing to do; the result of the file work arrives
    // later through `statusText` and `customPresets`.
    Q_INVOKABLE bool saveSelected(const QString& name);
    Q_INVOKABLE bool importUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool exportToUrl(const QString& presetId, const QUrl& fileUrl);
    Q_INVOKABLE bool remove(const QString& presetId);
    Q_INVOKABLE void clearStatus() { setStatus({}, false); }

    // Finishes queued file work. Called before exit.
    void shutdown();

Q_SIGNALS:
    // Before `presetsChanged`: QML hears that one ahead of any C++ receiver and asks for pictures at once
    void previewsChanged();
    void presetsChanged();
    void activePresetChanged();
    void statusChanged();

private:
    struct JobResult {
        QString message;
        bool isError = false;
    };

    void enqueue(std::function<JobResult()> work);
    void finishJob(const JobResult& result, std::vector<core::ColorPreset> custom);
    void setStatus(const QString& text, bool isError);
    void updateActivePreset();
    [[nodiscard]] const core::ColorPreset* find(const QString& presetId) const;
    // Null without a selection and for clips without a picture
    [[nodiscard]] const core::Clip* visualClip(const QString& clipId) const;

    ProjectController& projectController_;
    TimelineController& timelineController_;
    std::function<core::RationalTime()> playhead_;
    std::vector<core::ColorPreset> custom_;
    QString activePresetId_;
    QString statusText_;
    bool statusIsError_ = false;
    int pendingJobs_ = 0;
    int revision_ = 0;
    QThreadPool worker_; // Single thread
};

} // namespace cutpro::app
