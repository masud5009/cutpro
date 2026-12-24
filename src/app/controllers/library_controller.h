#pragma once

#include "controllers/library_previews.h"
#include "controllers/project_controller.h"
#include "controllers/template_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/core/model/stock_catalog.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QVariantList>

#include <cstdint>
#include <functional>
#include <memory>
#include <stop_token>

class QQuickImageProvider;

namespace cutpro::app {

// Stock videos and pictures, sample media for templates and the preview pictures of every library.
// Stock is drawn into `<appData>/stock_library` when it is first used, in the shape of the project.
class LibraryController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool showPictures READ showPictures WRITE setShowPictures NOTIFY stockChanged)
    Q_PROPERTY(QStringList stockCategories READ stockCategories NOTIFY stockChanged)
    Q_PROPERTY(QString stockCategory READ stockCategory WRITE setStockCategory NOTIFY stockChanged)
    Q_PROPERTY(QString stockSearch READ stockSearch WRITE setStockSearch NOTIFY stockChanged)
    // `{id, name, category, details, overlay}`
    Q_PROPERTY(QVariantList stockItems READ stockItems NOTIFY stockChanged)

    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(double progress READ progress NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    LibraryController(ProjectController& projectController,
                      MediaBinModel& mediaBinModel,
                      TemplateController& templateController,
                      std::function<core::RationalTime()> playhead,
                      QObject* parent = nullptr);
    ~LibraryController() override;

    [[nodiscard]] bool showPictures() const noexcept { return showPictures_; }
    void setShowPictures(bool pictures);
    [[nodiscard]] QStringList stockCategories() const;
    [[nodiscard]] QString stockCategory() const { return stockCategory_; }
    void setStockCategory(const QString& category);
    [[nodiscard]] QString stockSearch() const { return stockSearch_; }
    void setStockSearch(const QString& words);
    [[nodiscard]] QVariantList stockItems() const;

    [[nodiscard]] bool busy() const noexcept { return jobs_ > 0; }
    [[nodiscard]] double progress() const noexcept { return progress_; }
    [[nodiscard]] QString statusText() const { return statusText_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

    // Videos and pictures go to the end of the main track; overlays go above the playhead position
    // and are blended over what is there. Without `toTimeline` it only joins the project's media.
    Q_INVOKABLE bool addStock(const QString& id, bool toTimeline);
    // Puts a stock picture into every open place of the template, as one undo step.
    Q_INVOKABLE bool fillTemplateWithSamples();

    Q_INVOKABLE void cancel();
    Q_INVOKABLE void clearStatus() { setStatus({}, false); }

    [[nodiscard]] QQuickImageProvider* createImageProvider() const;
    void setColorPresets(std::vector<core::ColorPreset> presets) { previews_->setColorPresets(std::move(presets)); }
    void shutdown();

Q_SIGNALS:
    void stockChanged();
    void statusChanged();

private:
    using Finish = std::function<void()>; // Runs on the UI thread
    void enqueue(const QString& what, std::function<Finish(std::stop_token)> work);
    void setStatus(const QString& text, bool isError);
    void reportProgress(double value);
    [[nodiscard]] const core::MediaAsset* assetOfFile(const std::filesystem::path& file) const;
    [[nodiscard]] core::StockShape projectShape() const;
    [[nodiscard]] std::filesystem::path stockFolder() const;

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    TemplateController& templateController_;
    std::function<core::RationalTime()> playhead_;
    std::shared_ptr<LibraryPreviews> previews_ = std::make_shared<LibraryPreviews>();

    bool showPictures_ = false;
    QString stockCategory_ = QStringLiteral("All");
    QString stockSearch_;

    int jobs_ = 0;
    double progress_ = 0.0;
    QString statusText_;
    bool statusIsError_ = false;
    std::uint64_t projectEpoch_ = 0;
    bool shutDown_ = false;
    std::stop_source stop_;
    QThreadPool worker_; // Single thread
};

} // namespace cutpro::app
