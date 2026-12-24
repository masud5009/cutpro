#include "viewmodels/media_bin_model.h"

#include <cutpro/core/commands/project_commands.h>
#include <cutpro/media/cache/waveform_peak_builder.h>
#include <cutpro/media/probe/media_prober.h>

#include <QImage>
#include <QMetaObject>
#include <QPointer>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <system_error>
#include <utility>

namespace cutpro::app {

namespace {

[[nodiscard]] std::filesystem::path qStringToPath(const QString& s) {
    const QByteArray u8 = s.toUtf8();
    return std::filesystem::path(std::u8string(u8.begin(), u8.end()));
}

[[nodiscard]] QString pathToQString(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

[[nodiscard]] QString proxyStatusLabel(core::ProxyStatus st, double progress) {
    switch (st) {
        case core::ProxyStatus::Queued:
            return QStringLiteral("Proxy Queued");
        case core::ProxyStatus::Generating:
            return QStringLiteral("Proxy %1%").arg(static_cast<int>(std::round(progress * 100.0)));
        case core::ProxyStatus::Ready:
            return QStringLiteral("Proxy Ready");
        case core::ProxyStatus::Failed:
            return QStringLiteral("Proxy Failed");
        case core::ProxyStatus::None:
        default:
            return QStringLiteral("Original");
    }
}

[[nodiscard]] QVariantList downsamplePeaksToUiBars(const media::WaveformPeaks& peaks,
                                                   std::size_t maxBars = 192) {
    QVariantList bars;
    const std::size_t totalBuckets = peaks.bucketCount();
    if (totalBuckets == 0 || peaks.channelPeaks.empty()) {
        return bars;
    }

    const std::size_t barCount = std::min(maxBars, totalBuckets);
    bars.reserve(static_cast<qsizetype>(barCount));

    for (std::size_t b = 0; b < barCount; ++b) {
        const std::size_t startIdx = (b * totalBuckets) / barCount;
        const std::size_t endIdx = std::max(startIdx + 1U, ((b + 1U) * totalBuckets) / barCount);

        float maxAmp = 0.0f;
        for (const auto& ch : peaks.channelPeaks) {
            for (std::size_t k = startIdx; k < std::min(endIdx, ch.size()); ++k) {
                const float peakMag =
                    std::max(std::abs(ch[k].minSample), std::abs(ch[k].maxSample));
                maxAmp = std::max(maxAmp, peakMag);
            }
        }
        bars.push_back(std::clamp(static_cast<double>(maxAmp), 0.02, 1.0));
    }
    return bars;
}

} // namespace

MediaBinModel::MediaBinModel(ProjectController& projectController, QObject* parent)
    : QAbstractListModel(parent),
      projectController_(projectController),
      thumbDir_(projectController.appDataRoot() / "thumbnails"),
      waveformDir_(projectController.appDataRoot() / "waveforms"),
      proxyDiskCache_(std::make_shared<media::ProxyDiskCache>(
          projectController.appDataRoot() / "proxies",
          2ULL * 1024ULL * 1024ULL * 1024ULL)),
      proxyGenerator_(std::make_unique<media::ProxyGenerator>(proxyDiskCache_)),
      importWorker_([this](std::stop_token st) { importWorkerLoop(std::move(st)); }) {
    std::error_code ec;
    std::filesystem::create_directories(thumbDir_, ec);
    std::filesystem::create_directories(waveformDir_, ec);

    fileChecks_.setMaxThreadCount(1);
    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        proxyGenerator_->cancelAllJobs(); // Of the project before
        for (auto& [_, extras] : extrasById_) {
            extras.activeProxyJobId = 0;
        }
        syncFromProject();
        makeWantedProxies();
    });
    connect(&projectController_, &ProjectController::projectMutated, this, &MediaBinModel::syncFromProject);
}

MediaBinModel::~MediaBinModel() {
    importWorker_.request_stop();
    importCv_.notify_all();
    if (proxyGenerator_) {
        proxyGenerator_->cancelAllJobs();
    }
    fileChecks_.clear();
    fileChecks_.waitForDone();
}

int MediaBinModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(orderedAssetIds_.size());
}

QString MediaBinModel::formatDurationShort(const core::RationalTime& dur) {
    const double totalSec = std::max(0.0, dur.toSecondsDouble());
    const int wholeSec = static_cast<int>(std::floor(totalSec));
    const int mins = wholeSec / 60;
    const int secs = wholeSec % 60;
    const int tenths = static_cast<int>(std::round((totalSec - wholeSec) * 10.0)) % 10;
    return QStringLiteral("%1:%2.%3")
        .arg(mins, 2, 10, QLatin1Char('0'))
        .arg(secs, 2, 10, QLatin1Char('0'))
        .arg(tenths);
}

QVariant MediaBinModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        static_cast<std::size_t>(index.row()) >= orderedAssetIds_.size()) {
        return {};
    }

    const core::AssetId& id = orderedAssetIds_[static_cast<std::size_t>(index.row())];
    const auto assetIt = projectController_.project().assets.find(id);
    if (assetIt == projectController_.project().assets.end()) {
        return {};
    }
    const core::MediaAsset& asset = assetIt->second;
    const auto extIt = extrasById_.find(id);

    switch (role) {
        case AssetIdRole:
            return QString::fromStdString(asset.id.value());
        case NameRole:
        case Qt::DisplayRole:
            return QString::fromStdString(asset.name);
        case FilePathRole:
            return pathToQString(asset.filePath);
        case DurationTextRole:
            return formatDurationShort(asset.duration);
        case DurationSecondsRole:
            return asset.duration.toSecondsDouble();
        case ResolutionTextRole:
            if (asset.video.has_value()) {
                return QStringLiteral("%1x%2")
                    .arg(asset.video->width)
                    .arg(asset.video->height);
            }
            return QStringLiteral("Audio");
        case IsVfrRole:
            return asset.video.has_value() && asset.video->isVfr;
        case HasVideoRole:
            return asset.video.has_value();
        case HasAudioRole:
            return asset.audio.has_value();
        case ThumbnailUrlRole:
            return (extIt != extrasById_.end()) ? extIt->second.thumbnailUrl : QString();
        case ProxyStatusTextRole: {
            const double prog = (extIt != extrasById_.end()) ? extIt->second.proxyProgress : 0.0;
            return proxyStatusLabel(asset.proxy.status, prog);
        }
        case ProxyStatusCodeRole:
            return static_cast<int>(asset.proxy.status);
        case ProxyProgressRole:
            return (extIt != extrasById_.end()) ? extIt->second.proxyProgress : 0.0;
        case WaveformPeaksRole:
            return (extIt != extrasById_.end()) ? extIt->second.normalizedPeaks : QVariantList{};
        default:
            return {};
    }
}

QHash<int, QByteArray> MediaBinModel::roleNames() const {
    return {
        {AssetIdRole, "assetId"},
        {NameRole, "name"},
        {FilePathRole, "filePath"},
        {DurationTextRole, "durationText"},
        {DurationSecondsRole, "durationSeconds"},
        {ResolutionTextRole, "resolutionText"},
        {IsVfrRole, "isVfr"},
        {HasVideoRole, "hasVideo"},
        {HasAudioRole, "hasAudio"},
        {ThumbnailUrlRole, "thumbnailUrl"},
        {ProxyStatusTextRole, "proxyStatusText"},
        {ProxyStatusCodeRole, "proxyStatusCode"},
        {ProxyProgressRole, "proxyProgress"},
        {WaveformPeaksRole, "waveformPeaks"},
    };
}

void MediaBinModel::setProxyMode(int mode) {
    const auto wanted = static_cast<core::ProxyMode>(std::clamp(mode, 0, 2));
    if (proxyMode_ != wanted) {
        proxyMode_ = wanted;
        Q_EMIT proxyModeChanged();
        makeWantedProxies();
    }
}

void MediaBinModel::makeWantedProxies() {
    struct Check {
        core::AssetId id;
        std::filesystem::path file;
        std::filesystem::path proxy; // Empty: none yet
        bool wanted = false;
    };
    const bool small =
        projectController_.memoryBudgetManager().currentBudgets().profile == core::MemoryProfile::Low8GB;
    std::vector<Check> checks;
    for (const auto& [id, asset] : projectController_.project().assets) {
        const auto extras = extrasById_.find(id);
        if (extras != extrasById_.end() && extras->second.activeProxyJobId != 0) {
            continue;
        }
        const bool ready = asset.proxy.status == core::ProxyStatus::Ready;
        const bool interrupted =
            asset.proxy.status == core::ProxyStatus::Generating || asset.proxy.status == core::ProxyStatus::Queued;
        const bool wanted = core::wantsProxy(asset, proxyMode_, small);
        if (wanted || ready || interrupted) {
            checks.push_back({id, asset.filePath, ready ? asset.proxy.proxyPath : std::filesystem::path{}, wanted});
        }
    }
    if (checks.empty()) {
        return;
    }
    QPointer<MediaBinModel> self(this);
    fileChecks_.start([this, self, checks = std::move(checks)] {
        struct Finding {
            Check check;
            bool sourceThere = false;
        };
        std::vector<Finding> outdated;
        for (const Check& check : checks) {
            if (check.proxy.empty() || !media::ProxyDiskCache::isProxyFileCurrentForSource(check.file, check.proxy)) {
                std::error_code ec;
                outdated.push_back({check, std::filesystem::exists(check.file, ec)});
            }
        }
        QMetaObject::invokeMethod(
            this,
            [self, outdated = std::move(outdated)] {
                if (!self) {
                    return;
                }
                const auto& assets = self->projectController_.project().assets;
                for (const auto& [check, sourceThere] : outdated) {
                    const auto it = assets.find(check.id);
                    if (it == assets.end() || it->second.filePath != check.file ||
                        self->extrasById_[check.id].activeProxyJobId != 0) {
                        continue; // Changed meanwhile
                    }
                    if (it->second.proxy.status != core::ProxyStatus::None) {
                        self->projectController_.updateAssetProxyInfo(check.id, core::ProxyInfo{});
                    }
                    if (check.wanted && sourceThere) {
                        self->generateProxy(QString::fromStdString(check.id.value()));
                    }
                }
            },
            Qt::QueuedConnection);
    });
}

void MediaBinModel::setSelectedAssetId(const QString& assetId) {
    if (selectedAssetId_ != assetId) {
        selectedAssetId_ = assetId;
        Q_EMIT selectedAssetChanged();
    }
}

QString MediaBinModel::firstAssetId() const {
    if (orderedAssetIds_.empty()) {
        return {};
    }
    return QString::fromStdString(orderedAssetIds_.front().value());
}

QVariantList MediaBinModel::waveformPeaksForAsset(const std::string& assetId) const {
    if (const auto it = extrasById_.find(core::AssetId{assetId}); it != extrasById_.end()) {
        return it->second.normalizedPeaks;
    }
    return {};
}

QString MediaBinModel::thumbnailUrlForAsset(const std::string& assetId) const {
    if (const auto it = extrasById_.find(core::AssetId{assetId}); it != extrasById_.end()) {
        return it->second.thumbnailUrl;
    }
    return {};
}

void MediaBinModel::importUrls(const QList<QUrl>& fileUrls) {
    QStringList paths;
    paths.reserve(fileUrls.size());
    for (const QUrl& u : fileUrls) {
        paths.push_back(u.isLocalFile() ? u.toLocalFile() : u.toString());
    }
    importFilePaths(paths);
}

void MediaBinModel::importFilePaths(const QStringList& filePaths) {
    std::vector<ImportRequest> requests;
    for (const QString& p : filePaths) {
        if (!p.trimmed().isEmpty()) {
            requests.emplace_back().path = qStringToPath(p.trimmed());
        }
    }
    enqueueImports(std::move(requests));
}

void MediaBinModel::importFile(ImportRequest request) {
    std::vector<ImportRequest> requests;
    requests.push_back(std::move(request));
    enqueueImports(std::move(requests));
}

void MediaBinModel::setThumbnail(const core::AssetId& id, const QString& url) {
    extrasById_[id].thumbnailUrl = url;
    const auto it = std::find(orderedAssetIds_.begin(), orderedAssetIds_.end(), id);
    if (it != orderedAssetIds_.end()) {
        const QModelIndex at = index(static_cast<int>(it - orderedAssetIds_.begin()), 0);
        Q_EMIT dataChanged(at, at, {ThumbnailUrlRole});
    }
}

void MediaBinModel::enqueueImports(std::vector<ImportRequest> requests) {
    if (requests.empty()) {
        return;
    }
    const bool wasBusy = busyImporting();
    {
        std::scoped_lock lock(importMutex_);
        for (ImportRequest& request : requests) {
            importQueue_.push_back(std::move(request));
            ++pendingImports_;
        }
    }
    if (wasBusy != busyImporting()) {
        Q_EMIT busyImportingChanged();
    }
    projectController_.setStatusMessage(QStringLiteral("Importing media in background..."));
    importCv_.notify_all();
}

void MediaBinModel::importWorkerLoop(std::stop_token stopToken) {
    QPointer<MediaBinModel> weakSelf(this);

    while (!stopToken.stop_requested()) {
        ImportRequest request;
        {
            std::unique_lock lock(importMutex_);
            importCv_.wait(lock, [&]() {
                return stopToken.stop_requested() || !importQueue_.empty();
            });
            if (stopToken.stop_requested()) {
                return;
            }
            request = std::move(importQueue_.front());
            importQueue_.pop_front();
        }
        const std::filesystem::path nextPath = request.path;

        const auto idNum = nextAssetSeq_.fetch_add(1, std::memory_order_relaxed);
        const core::AssetId newId{"asset_" + std::to_string(idNum) + "_" +
                                  std::to_string(
                                      std::chrono::steady_clock::now().time_since_epoch().count() %
                                      1000000)};

        auto probedRes = media::MediaProber::probeFile(nextPath, newId);
        if (!probedRes) {
            const QString qPath = pathToQString(nextPath);
            const QString qErr = QString::fromStdString(probedRes.error().message);
            QMetaObject::invokeMethod(
                this,
                [weakSelf, qPath, qErr, done = std::move(request.done)]() {
                    if (!weakSelf) return;
                    if (weakSelf->pendingImports_ > 0) {
                        --weakSelf->pendingImports_;
                        Q_EMIT weakSelf->busyImportingChanged();
                    }
                    weakSelf->projectController_.setStatusMessage(
                        QStringLiteral("Import failed: ") + qErr);
                    Q_EMIT weakSelf->importFailed(qPath, qErr);
                    if (done) {
                        done(qErr);
                    }
                },
                Qt::QueuedConnection);
            continue;
        }

        CompletedImportJob job;
        job.asset = std::move(probedRes->asset);
        if (!request.name.empty()) {
            job.asset.name = request.name;
        }
        job.asset.licenseNote = request.licenseNote;
        job.request = std::move(request);

        // Extract thumbnail off-UI-thread if video stream exists
        if (job.asset.video.has_value() && !stopToken.stop_requested()) {
            auto thumbRes = media::ThumbnailCache::extractThumbnail(
                nextPath, core::RationalTime{0, core::Rational{1, 1}}, 160, 90, stopToken);
            if (thumbRes && thumbRes.value() != nullptr) {
                const auto& img = *thumbRes.value();
                QImage qimg(img.rgbaPixels.data(),
                            static_cast<int>(img.width),
                            static_cast<int>(img.height),
                            static_cast<int>(img.width * 4U),
                            QImage::Format_RGBA8888);
                const std::filesystem::path pngPath =
                    thumbDir_ / (newId.value() + ".png");
                if (qimg.save(pathToQString(pngPath), "PNG")) {
                    job.thumbnailUrl = QUrl::fromLocalFile(pathToQString(pngPath)).toString();
                }
            }
        }

        // Build waveform peaks & save `.pkf` cache file off-UI-thread if audio exists
        if (job.asset.audio.has_value() && !stopToken.stop_requested()) {
            auto peaksRes =
                media::WaveformPeakBuilder::buildFromMediaFile(nextPath, 512, stopToken);
            if (peaksRes) {
                const std::filesystem::path pkfPath =
                    waveformDir_ / (newId.value() + ".pkf");
                (void)media::WaveformPeakBuilder::savePeakFile(peaksRes.value(), pkfPath);
                job.normalizedPeaks = downsamplePeaksToUiBars(peaksRes.value(), 192);
            }
        }

        if (stopToken.stop_requested()) {
            return;
        }

        QMetaObject::invokeMethod(
            this,
            [weakSelf, finished = std::move(job)]() mutable {
                if (!weakSelf) return;
                weakSelf->onBackgroundImportFinished(std::move(finished));
            },
            Qt::QueuedConnection);
    }
}

void MediaBinModel::onBackgroundImportFinished(CompletedImportJob completed) {
    if (pendingImports_ > 0) {
        --pendingImports_;
        Q_EMIT busyImportingChanged();
    }

    const core::AssetId id = completed.asset.id;
    const QString nameQ = QString::fromStdString(completed.asset.name);
    const bool wantsProxy = core::wantsProxy(
        completed.asset, proxyMode_,
        projectController_.memoryBudgetManager().currentBudgets().profile == core::MemoryProfile::Low8GB);

    UiAssetExtras extras;
    extras.thumbnailUrl = std::move(completed.thumbnailUrl);
    extras.normalizedPeaks = std::move(completed.normalizedPeaks);
    extrasById_[id] = std::move(extras);

    ImportRequest& request = completed.request;
    if (request.prepare) {
        request.prepare(completed.asset);
    }
    std::unique_ptr<core::ICommand> command;
    if (std::unique_ptr<core::ICommand> place =
            request.place ? request.place(completed.asset) : nullptr) {
        auto both = std::make_unique<core::MacroCommand>(place->description());
        both->addCommand(std::make_unique<core::AddAssetCommand>(std::move(completed.asset)));
        both->addCommand(std::move(place));
        command = std::move(both);
    } else {
        command = std::make_unique<core::AddAssetCommand>(std::move(completed.asset));
    }
    const bool added = projectController_.executeCommand(std::move(command));
    if (added) {
        syncFromProject();
        if (selectedAssetId_.isEmpty()) {
            setSelectedAssetId(QString::fromStdString(id.value()));
        }
        projectController_.setStatusMessage(QStringLiteral("Imported ") + nameQ);
        Q_EMIT assetImported(QString::fromStdString(id.value()), nameQ);

        if (wantsProxy) {
            generateProxy(QString::fromStdString(id.value()));
        }
    } else {
        extrasById_.erase(id);
    }
    if (request.done) {
        request.done(added ? QString() : projectController_.statusMessage());
    }
}

void MediaBinModel::generateProxy(const QString& assetId) {
    const core::AssetId id{assetId.toStdString()};
    const auto it = projectController_.project().assets.find(id);
    if (it == projectController_.project().assets.end() ||
        it->second.filePath.empty() ||
        it->second.kind == core::MediaKind::Image ||
        !it->second.video.has_value()) {
        return;
    }

    core::ProxyInfo queuedInfo = it->second.proxy;
    queuedInfo.status = core::ProxyStatus::Generating;
    projectController_.updateAssetProxyInfo(id, queuedInfo);
    extrasById_[id].proxyProgress = 0.01;

    QPointer<MediaBinModel> weakSelf(this);
    const std::filesystem::path srcPath = it->second.filePath;

    media::ProxyJobOptions options;
    if (it->second.video->height > it->second.video->width) {
        options.profile.maxHeight = 960; // 540 across, like the wide ones have 540 down
    }

    const std::uint64_t jobId = proxyGenerator_->enqueueJob(
        id,
        srcPath,
        options,
        [weakSelf, id](std::uint64_t, double prog) {
            if (!weakSelf) return;
            QMetaObject::invokeMethod(
                weakSelf.data(),
                [weakSelf, id, prog]() {
                    if (!weakSelf) return;
                    weakSelf->extrasById_[id].proxyProgress = prog;
                    weakSelf->syncFromProject();
                },
                Qt::QueuedConnection);
        },
        [weakSelf, id](std::uint64_t, core::Result<media::ProxyJobResult> res) {
            if (!weakSelf) return;
            QMetaObject::invokeMethod(
                weakSelf.data(),
                [weakSelf, id, r = std::move(res)]() {
                    if (!weakSelf) return;
                    auto& ex = weakSelf->extrasById_[id];
                    ex.activeProxyJobId = 0;
                    core::ProxyInfo updated;
                    if (r && !r->proxyPath.empty()) {
                        updated.proxyPath = r->proxyPath;
                        updated.status = core::ProxyStatus::Ready;
                        updated.width = r->width;
                        updated.height = r->height;
                        ex.proxyProgress = 1.0;
                        weakSelf->projectController_.setStatusMessage(
                            QStringLiteral("540p proxy ready"));
                    } else {
                        updated.status = core::ProxyStatus::Failed;
                        ex.proxyProgress = 0.0;
                    }
                    weakSelf->projectController_.updateAssetProxyInfo(id, updated);
                },
                Qt::QueuedConnection);
        });

    extrasById_[id].activeProxyJobId = jobId;
    syncFromProject();
}

void MediaBinModel::cancelProxy(const QString& assetId) {
    const core::AssetId id{assetId.toStdString()};
    if (const auto it = extrasById_.find(id);
        it != extrasById_.end() && it->second.activeProxyJobId != 0) {
        proxyGenerator_->cancelJob(it->second.activeProxyJobId);
        it->second.activeProxyJobId = 0;
        it->second.proxyProgress = 0.0;
        core::ProxyInfo noneInfo;
        noneInfo.status = core::ProxyStatus::None;
        projectController_.updateAssetProxyInfo(id, noneInfo);
    }
}

void MediaBinModel::setPlaybackActive(bool active) {
    if (proxyGenerator_) {
        proxyGenerator_->setPlaybackActive(active);
    }
}

void MediaBinModel::syncFromProject() {
    const auto& assets = projectController_.project().assets;
    std::vector<core::AssetId> freshIds;
    freshIds.reserve(assets.size());

    // Keep existing insertion order where possible, appending newly added real media assets cleanly
    // (skipping path-less synthetic template placeholder assets).
    for (const core::AssetId& existing : orderedAssetIds_) {
        const auto aIt = assets.find(existing);
        if (aIt != assets.end() && !aIt->second.filePath.empty()) {
            freshIds.push_back(existing);
        }
    }
    for (const auto& [id, asset] : assets) {
        if (asset.filePath.empty()) {
            continue;
        }
        if (std::find(freshIds.begin(), freshIds.end(), id) == freshIds.end()) {
            freshIds.push_back(id);
        }
    }
    // Sort newly loaded project assets deterministically if model was empty
    if (orderedAssetIds_.empty() && freshIds.size() > 1) {
        std::sort(freshIds.begin(), freshIds.end());
    }

    if (!selectedAssetId_.isEmpty()) {
        const core::AssetId sel{selectedAssetId_.toStdString()};
        if (std::find(freshIds.begin(), freshIds.end(), sel) == freshIds.end()) {
            setSelectedAssetId(freshIds.empty()
                                   ? QString()
                                   : QString::fromStdString(freshIds.front().value()));
        }
    } else if (!freshIds.empty()) {
        setSelectedAssetId(QString::fromStdString(freshIds.front().value()));
    }

    if (freshIds != orderedAssetIds_) {
        beginResetModel();
        orderedAssetIds_ = std::move(freshIds);
        endResetModel();
        Q_EMIT countChanged();
    } else if (!orderedAssetIds_.empty()) {
        Q_EMIT dataChanged(index(0, 0), index(static_cast<int>(orderedAssetIds_.size()) - 1, 0));
    }
}

} // namespace cutpro::app
