#pragma once

#include "controllers/project_controller.h"

#include <cutpro/core/jobs/preview_load.h>
#include <cutpro/media/cache/thumbnail_cache.h>
#include <cutpro/media/proxy/proxy_disk_cache.h>
#include <cutpro/media/proxy/proxy_generator.h>

#include <QAbstractListModel>
#include <QHash>
#include <QList>
#include <QString>
#include <QThreadPool>
#include <QUrl>
#include <QVariantList>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace cutpro::app {

// Asynchronous off-UI-thread Media Bin model (`QAbstractListModel`).
// - Runs `MediaProber`, `ThumbnailCache` extraction, and `WaveformPeakBuilder` `.pkf` generation
//   strictly on background worker threads.
// - Manages `ProxyDiskCache` and `ProxyGenerator` (with live progress, manual generate/cancel,
//   small copies of heavy clips without being asked, and a pause while something plays).
class MediaBinModel : public QAbstractListModel {
    Q_OBJECT

    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(bool busyImporting READ busyImporting NOTIFY busyImportingChanged)
    // When small copies are made without being asked: 0 = never, 1 = heavy clips, 2 = all clips
    Q_PROPERTY(int proxyMode READ proxyMode WRITE setProxyMode NOTIFY proxyModeChanged)
    Q_PROPERTY(QString selectedAssetId READ selectedAssetId WRITE setSelectedAssetId NOTIFY selectedAssetChanged)

public:
    enum Roles {
        AssetIdRole = Qt::UserRole + 1,
        NameRole,
        FilePathRole,
        DurationTextRole,
        DurationSecondsRole,
        ResolutionTextRole,
        IsVfrRole,
        HasVideoRole,
        HasAudioRole,
        ThumbnailUrlRole,
        ProxyStatusTextRole,
        ProxyStatusCodeRole,
        ProxyProgressRole,
        WaveformPeaksRole,
    };
    Q_ENUM(Roles)

    // One file to add to the project, with everything that must happen in the same undo step
    struct ImportRequest {
        std::filesystem::path path;
        std::string name;        // Empty: the file name
        std::string licenseNote; // Where it came from and the credit it needs
        std::function<void(core::MediaAsset&)> prepare; // Last changes before it is added
        std::function<std::unique_ptr<core::ICommand>(const core::MediaAsset&)> place;
        std::function<void(const QString& error)> done; // UI thread; an empty text means success
    };

    explicit MediaBinModel(ProjectController& projectController, QObject* parent = nullptr);
    ~MediaBinModel() override;

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] bool busyImporting() const noexcept { return pendingImports_ > 0; }
    [[nodiscard]] int proxyMode() const noexcept { return static_cast<int>(proxyMode_); }
    void setProxyMode(int mode);

    [[nodiscard]] QString selectedAssetId() const { return selectedAssetId_; }
    void setSelectedAssetId(const QString& assetId);
    Q_INVOKABLE [[nodiscard]] QString firstAssetId() const;
    [[nodiscard]] const std::vector<core::AssetId>& assetIds() const noexcept { return orderedAssetIds_; }

    [[nodiscard]] std::shared_ptr<media::ProxyDiskCache> proxyDiskCache() const noexcept {
        return proxyDiskCache_;
    }

    [[nodiscard]] QVariantList waveformPeaksForAsset(const std::string& assetId) const;
    [[nodiscard]] QString thumbnailUrlForAsset(const std::string& assetId) const;

    Q_INVOKABLE void importUrls(const QList<QUrl>& fileUrls);
    Q_INVOKABLE void importFilePaths(const QStringList& filePaths);
    void importFile(ImportRequest request);
    void setThumbnail(const core::AssetId& id, const QString& url);
    Q_INVOKABLE void generateProxy(const QString& assetId);
    Q_INVOKABLE void cancelProxy(const QString& assetId);

public Q_SLOTS:
    void setPlaybackActive(bool active);
    void syncFromProject();

Q_SIGNALS:
    void countChanged();
    void busyImportingChanged();
    void proxyModeChanged();
    void selectedAssetChanged();
    void assetImported(const QString& assetId, const QString& assetName);
    void importFailed(const QString& filePath, const QString& errorMessage);

private:
    struct UiAssetExtras {
        QString thumbnailUrl;
        QVariantList normalizedPeaks; // 256 normalized [0..1] amplitude bars for timeline clips
        double proxyProgress = 0.0;
        std::uint64_t activeProxyJobId = 0;
    };

    struct CompletedImportJob {
        core::MediaAsset asset;
        QString thumbnailUrl;
        QVariantList normalizedPeaks;
        ImportRequest request;
    };

    void enqueueImports(std::vector<ImportRequest> requests);
    void importWorkerLoop(std::stop_token stopToken);
    void onBackgroundImportFinished(CompletedImportJob completed);
    // For the clips that want a copy and have none. Copies that are gone or out of date are made again.
    void makeWantedProxies();
    static QString formatDurationShort(const core::RationalTime& dur);

    ProjectController& projectController_;
    std::filesystem::path thumbDir_;
    std::filesystem::path waveformDir_;

    std::shared_ptr<media::ProxyDiskCache> proxyDiskCache_;
    std::unique_ptr<media::ProxyGenerator> proxyGenerator_;

    std::vector<core::AssetId> orderedAssetIds_;
    std::unordered_map<core::AssetId, UiAssetExtras> extrasById_;

    core::ProxyMode proxyMode_ = core::ProxyMode::HeavyOnly;
    QThreadPool fileChecks_;
    int pendingImports_ = 0;
    QString selectedAssetId_;

    std::mutex importMutex_;
    std::condition_variable importCv_;
    std::deque<ImportRequest> importQueue_;
    std::atomic<std::uint64_t> nextAssetSeq_{1};
    std::jthread importWorker_;
};

} // namespace cutpro::app
