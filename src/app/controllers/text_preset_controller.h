#pragma once

#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"
#include "viewmodels/inspector_model.h"

#include <cutpro/core/model/text_preset.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QUrl>
#include <QVariantList>

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

class QQuickImageProvider;

namespace cutpro::app {

// Text browser: built-in styles, titles, lower thirds, animated / 3D titles and caption looks, plus
// the user's `.cptext` library in `<appData>/text_presets`. All file work runs on one worker thread.
class TextPresetController : public QObject {
    Q_OBJECT

    Q_PROPERTY(QStringList categories READ categories CONSTANT)
    Q_PROPERTY(QString categoryFilter READ categoryFilter WRITE setCategoryFilter NOTIFY presetsChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY presetsChanged)
    // Filtered cards: `{id, name, category, sampleText, isCustom, previewSource}`. The id of a user
    // preset is `custom:<file stem>`.
    Q_PROPERTY(QVariantList presets READ presets NOTIFY presetsChanged)
    // Every caption look, whatever the current filter
    Q_PROPERTY(QVariantList captionPresets READ captionPresets CONSTANT)
    Q_PROPERTY(int customCount READ customCount NOTIFY presetsChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    static constexpr const char* kImageProviderId = "textpreset";

    // User presets as seen by the preview image thread
    struct SharedLibrary {
        std::mutex mutex;
        std::vector<core::TextPreset> presets;
    };

    TextPresetController(ProjectController& projectController,
                         TimelineController& timelineController,
                         InspectorModel& inspectorModel,
                         QObject* parent = nullptr);
    ~TextPresetController() override;

    [[nodiscard]] QStringList categories() const;
    [[nodiscard]] QString categoryFilter() const { return categoryFilter_; }
    void setCategoryFilter(const QString& category);
    [[nodiscard]] QString searchQuery() const { return searchQuery_; }
    void setSearchQuery(const QString& query);
    [[nodiscard]] QVariantList presets() const { return cards_; }
    [[nodiscard]] QVariantList captionPresets() const;
    [[nodiscard]] int customCount() const noexcept { return static_cast<int>(custom_.size()); }
    [[nodiscard]] bool busy() const noexcept { return pendingJobs_ > 0; }
    [[nodiscard]] QString statusText() const { return statusText_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

    [[nodiscard]] std::filesystem::path userPresetsDirectory() const;

    // Renders `image://textpreset/<id>` cards off the UI thread. The QML engine takes ownership.
    [[nodiscard]] QQuickImageProvider* createImageProvider() const;

    // Adds the finished title at the playhead (or at `atSeconds` when it is not negative).
    Q_INVOKABLE bool insertPreset(const QString& presetId, double atSeconds = -1.0);
    // Restyles the selected text clip and keeps its wording.
    Q_INVOKABLE bool applyPresetToSelection(const QString& presetId);

    // File results arrive later through `statusText` and `presets`.
    Q_INVOKABLE bool saveSelectedAsPreset(const QString& name);
    Q_INVOKABLE bool exportPresetToUrl(const QString& presetId, const QUrl& fileUrl);
    Q_INVOKABLE bool importPresetUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool deletePreset(const QString& presetId);
    Q_INVOKABLE void clearStatus();

    // Finishes queued file work. Called before exit.
    void shutdown();

Q_SIGNALS:
    void presetsChanged();
    void statusChanged();

private:
    struct JobResult {
        QString message;
        bool isError = false;
    };

    void enqueue(std::function<JobResult()> work);
    void finishJob(const JobResult& result, std::vector<core::TextPreset> custom);
    void rebuildCards();
    void setStatus(const QString& text, bool isError);
    [[nodiscard]] const core::TextPreset* findPreset(const QString& presetId) const;
    [[nodiscard]] QVariantMap makeCard(const core::TextPreset& preset) const;

    ProjectController& projectController_;
    TimelineController& timelineController_;
    InspectorModel& inspectorModel_;
    std::vector<core::TextPreset> custom_;
    std::shared_ptr<SharedLibrary> shared_ = std::make_shared<SharedLibrary>();
    QVariantList cards_;
    QString categoryFilter_ = QStringLiteral("All");
    QString searchQuery_;
    QString statusText_;
    bool statusIsError_ = false;
    int pendingJobs_ = 0;
    int libraryRevision_ = 0; // Part of custom preview URLs, so an edited library is drawn again
    QThreadPool worker_;      // Single thread
};

} // namespace cutpro::app
