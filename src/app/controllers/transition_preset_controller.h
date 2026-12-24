#pragma once

#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"

#include <cutpro/core/model/custom_transition_preset.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QUrl>
#include <QVariantList>

#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

namespace cutpro::app {

// Transition browser (category chips + search over the built-in catalog and the user's `.cptran`
// library) and preset save / import / export / delete. All file work runs on one worker thread, in
// order; the library lives in `<appData>/transitions`.
class TransitionPresetController : public QObject {
    Q_OBJECT

    Q_PROPERTY(QStringList categories READ categories CONSTANT)
    Q_PROPERTY(QString categoryFilter READ categoryFilter WRITE setCategoryFilter NOTIFY transitionsChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY transitionsChanged)
    // Filtered cards: `{id, name, category, defaultDurationSec, isPreset, baseName}`. The id of a
    // user preset is `custom:<file stem>`.
    Q_PROPERTY(QVariantList transitions READ transitions NOTIFY transitionsChanged)
    Q_PROPERTY(int presetCount READ presetCount NOTIFY transitionsChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    TransitionPresetController(ProjectController& projectController,
                               TimelineController& timelineController,
                               QObject* parent = nullptr);
    ~TransitionPresetController() override;

    [[nodiscard]] QStringList categories() const;
    [[nodiscard]] QString categoryFilter() const { return categoryFilter_; }
    void setCategoryFilter(const QString& category);
    [[nodiscard]] QString searchQuery() const { return searchQuery_; }
    void setSearchQuery(const QString& query);
    [[nodiscard]] QVariantList transitions() const { return transitions_; }
    [[nodiscard]] int presetCount() const noexcept { return static_cast<int>(presets_.size()); }
    [[nodiscard]] bool busy() const noexcept { return pendingJobs_ > 0; }
    [[nodiscard]] QString statusText() const { return statusText_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

    [[nodiscard]] std::filesystem::path userPresetsDirectory() const;

    // Built-in slug or `custom:<id>`, applied to the selected transition, cut or clip as one undo step.
    Q_INVOKABLE bool applyTransition(const QString& transitionOrPresetId);

    // The next four return false at once when there is nothing to do; file results arrive later
    // through `statusText` and `transitions`.
    Q_INVOKABLE bool saveSelectedAsPreset(const QString& name);
    Q_INVOKABLE bool exportSelectedToUrl(const QString& name, const QUrl& fileUrl);
    Q_INVOKABLE bool exportPresetToUrl(const QString& presetId, const QUrl& fileUrl);
    // Copies the file (and its matte) into the library. With `applyToSelected` it also lands on the
    // transition selected now, provided it is still selected when loading finishes.
    Q_INVOKABLE bool importPresetUrl(const QUrl& fileUrl, bool applyToSelected = false);
    Q_INVOKABLE bool deletePreset(const QString& presetId);
    Q_INVOKABLE void clearStatus();

    // Finishes queued file work. Called before exit.
    void shutdown();

Q_SIGNALS:
    void transitionsChanged();
    void statusChanged();

private:
    struct JobResult {
        QString message;
        bool isError = false;
        std::optional<core::CustomTransitionPreset> presetToApply;
    };

    void enqueue(std::function<JobResult()> work, const QString& applyToTransitionId = QString());
    void finishJob(JobResult result,
                   std::vector<core::CustomTransitionPreset> presets,
                   const QString& applyToTransitionId);
    void rebuildTransitions();
    void setStatus(const QString& text, bool isError);
    [[nodiscard]] std::optional<core::CustomTransitionPreset> presetFromSelection(
        const QString& name);
    [[nodiscard]] const core::CustomTransitionPreset* findPreset(const QString& presetId) const;

    ProjectController& projectController_;
    TimelineController& timelineController_;
    std::vector<core::CustomTransitionPreset> presets_;
    QVariantList transitions_;
    QString categoryFilter_ = QStringLiteral("All");
    QString searchQuery_;
    QString statusText_;
    bool statusIsError_ = false;
    int pendingJobs_ = 0;
    QThreadPool worker_; // Single thread
};

} // namespace cutpro::app
