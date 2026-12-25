#include "viewmodels/media_bin_model.h"

#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/model/media_library.h>
#include <cutpro/media/cache/waveform_peak_builder.h>
#include <cutpro/media/probe/media_prober.h>

#include <QCryptographicHash>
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

constexpr std::uintmax_t kMaxThumbnailBytes = 64ULL * 1024 * 1024;
constexpr std::uintmax_t kMaxWaveformBytes = 256ULL * 1024 * 1024;

// The same for the same file, in every project. Another one when the file has changed.
[[nodiscard]] std::string previewKey(const std::filesystem::path& file) {
    const auto [size, ticks] = core::captureMediaFileSignature(file);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(pathToQString(file).toUtf8());
    hash.addData(QByteArray::number(static_cast<qulonglong>(size)) + '|' + QByteArray::number(static_cast<qlonglong>(ticks)));
    return hash.result().toHex().left(24).toStdString();
}

// Removes the oldest files until the rest fits
void trimFolder(const std::filesystem::path& folder, std::uintmax_t most) {
    std::error_code ec;
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::directory_entry>> files;
    std::uintmax_t total = 0;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        if (entry.is_regular_file(ec)) {
            total += entry.file_size(ec);
            files.emplace_back(entry.last_write_time(ec), entry);
        }
    }
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [_, entry] : files) {
        if (total <= most) break;
        const std::uintmax_t size = entry.file_size(ec);
        if (std::filesystem::remove(entry.path(), ec)) total -= size;
    }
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
    restorer_.setMaxThreadCount(1);
    restorer_.start([thumbnails = thumbDir_, waveforms = waveformDir_] {
        trimFolder(thumbnails, kMaxThumbnailBytes);
        trimFolder(waveforms, kMaxWaveformBytes);
    });
    previewTimer_.setSingleShot(true);
    previewTimer_.setInterval(120);
    connect(&previewTimer_, &QTimer::timeout, this, [this] {
        if (!orderedAssetIds_.empty()) {
            Q_EMIT dataChanged(index(0, 0), index(static_cast<int>(orderedAssetIds_.size()) - 1, 0),
                               {ThumbnailUrlRole, WaveformPeaksRole, MissingRole});
        }
        Q_EMIT previewsChanged();
    });
    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        proxyGenerator_->cancelAllJobs(); // Of the project before
        std::erase_if(extrasById_, [this](const auto& entry) {
            return !projectController_.project().assets.contains(entry.first);
        });
        for (auto& [_, extras] : extrasById_) {
            extras.activeProxyJobId = 0;
            extras.file.clear(); // What was being restored has stopped
        }
        missing_.clear();
        restoring_.request_stop();
        restoring_ = std::stop_source();
        {
            std::scoped_lock lock(restoreMutex_);
            restoringFile_.request_stop();
        }
        restoreCv_.notify_all();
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
    restoring_.request_stop();
    {
        std::scoped_lock lock(restoreMutex_);
        restoringFile_.request_stop();
    }
    restoreCv_.notify_all();
    restorer_.clear();
    restorer_.waitForDone();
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
        case FolderIdRole:
            return QString::fromStdString(asset.folderId.value());
        case MissingRole:
            return isMissing(id);
        case InputColorProfileRole:
            return QString::fromUtf8(core::toString(asset.inputColorProfile).data(),
                                     static_cast<qsizetype>(
                                         core::toString(asset.inputColorProfile).size()));
        case InputColorLabelRole: {
            if (asset.inputColorProfile == core::InputColorProfile::Auto) {
                const core::InputColorProfile resolved = core::resolveAssetInputColorProfile(asset);
                const auto& info = core::inputColorProfileInfo(resolved);
                return QStringLiteral("Automatic (%1)")
                    .arg(QString::fromUtf8(info.displayName.data(),
                                           static_cast<qsizetype>(info.displayName.size())));
            }
            const auto& info = core::inputColorProfileInfo(asset.inputColorProfile);
            return QString::fromUtf8(info.displayName.data(),
                                     static_cast<qsizetype>(info.displayName.size()));
        }
        case InputColorBadgeRole: {
            if (!asset.video.has_value()) {
                return QString();
            }
            const core::InputColorProfile resolved = core::resolveAssetInputColorProfile(asset);
            const auto& info = core::inputColorProfileInfo(resolved);
            return QString::fromUtf8(info.shortBadge.data(),
                                     static_cast<qsizetype>(info.shortBadge.size()));
        }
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
        {FolderIdRole, "folderId"},
        {MissingRole, "isMissing"},
        {InputColorProfileRole, "inputColorProfile"},
        {InputColorLabelRole, "inputColorLabel"},
        {InputColorBadgeRole, "inputColorBadge"},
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
            ImportRequest& request = requests.emplace_back();
            request.path = qStringToPath(p.trimmed());
            request.folderId = importFolder_;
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

void MediaBinModel::setMissing(std::set<core::AssetId> assets) {
    if (assets == missing_) return;
    for (const core::AssetId& id : missing_) {
        if (!assets.contains(id)) extrasById_[id].file.clear(); // It is back
    }
    missing_ = std::move(assets);
    restorePreviews();
    previewTimer_.start();
}

MediaBinModel::Previews MediaBinModel::loadPreviews(const core::MediaAsset& asset, const std::stop_token& stop) const {
    Previews out;
    std::error_code ec;
    if (stop.stop_requested() || !std::filesystem::is_regular_file(asset.filePath, ec)) return out;
    const std::string key = previewKey(asset.filePath);

    if (asset.video.has_value()) {
        // Edited pictures have their own, which shows what is see-through
        const std::filesystem::path own = asset.filePath.parent_path() / "thumbnails" / asset.filePath.filename();
        const core::InputColorProfile effProfile = core::resolveAssetInputColorProfile(asset);
        const std::string profSuffix =
            core::isLogColorProfile(effProfile)
                ? ("_" + std::string(core::toString(effProfile)))
                : std::string{};
        const std::filesystem::path png = thumbDir_ / (key + profSuffix + ".png");
        if (asset.imageEdit.has_value() && std::filesystem::exists(own, ec) &&
            !core::isLogColorProfile(effProfile)) {
            out.thumbnailUrl = QUrl::fromLocalFile(pathToQString(own)).toString();
        } else if (std::filesystem::exists(png, ec)) {
            out.thumbnailUrl = QUrl::fromLocalFile(pathToQString(png)).toString();
        } else if (const auto made = media::ThumbnailCache::extractThumbnail(
                       asset.filePath, core::RationalTime{0, core::Rational{1, 1}}, 160, 90, stop, effProfile);
                   made && made.value() != nullptr) {
            const auto& img = *made.value();
            const QImage picture(img.rgbaPixels.data(), static_cast<int>(img.width), static_cast<int>(img.height),
                                 static_cast<int>(img.width * 4U), QImage::Format_RGBA8888);
            if (picture.save(pathToQString(png), "PNG")) {
                out.thumbnailUrl = QUrl::fromLocalFile(pathToQString(png)).toString();
            }
        }
    }
    if (asset.audio.has_value() && !stop.stop_requested()) {
        const std::filesystem::path pkf = waveformDir_ / (key + ".pkf");
        auto peaks = std::filesystem::exists(pkf, ec) ? media::WaveformPeakBuilder::loadPeakFile(pkf)
                                                      : core::Result<media::WaveformPeaks>(core::Err(core::ErrorCode::NotFound, ""));
        if (!peaks) {
            peaks = media::WaveformPeakBuilder::buildFromMediaFile(asset.filePath, 512, stop);
            if (peaks && !stop.stop_requested()) (void)media::WaveformPeakBuilder::savePeakFile(peaks.value(), pkf);
        }
        if (peaks) out.normalizedPeaks = downsamplePeaksToUiBars(peaks.value(), 192);
    }
    return out;
}

void MediaBinModel::restorePreviews() {
    std::vector<core::MediaAsset> wanted;
    bool otherFile = false;
    for (const auto& [id, asset] : projectController_.project().assets) {
        if (asset.filePath.empty() || missing_.contains(id)) continue;
        const core::InputColorProfile effProfile = core::resolveAssetInputColorProfile(asset);
        UiAssetExtras& extras = extrasById_[id];
        if (extras.file == asset.filePath && extras.renderedProfile == effProfile) continue;
        if (extras.file != asset.filePath) {
            otherFile = true;
        }
        extras.file = asset.filePath;
        extras.renderedProfile = effProfile;
        wanted.push_back(asset);
    }
    if (otherFile) {
        // Not at once: this can be in the middle of a change
        QMetaObject::invokeMethod(this, &MediaBinModel::makeWantedProxies, Qt::QueuedConnection);
    }
    for (core::MediaAsset& asset : wanted) {
        const core::InputColorProfile effProfile = core::resolveAssetInputColorProfile(asset);
        restorer_.start([this, asset = std::move(asset), effProfile, stop = restoring_.get_token()] {
            Previews previews;
            for (;;) {
                std::stop_token file;
                {
                    std::unique_lock lock(restoreMutex_);
                    restoreCv_.wait(lock, [&] { return stop.stop_requested() || !restorePaused_; });
                    if (stop.stop_requested()) return;
                    restoringFile_ = std::stop_source();
                    file = restoringFile_.get_token();
                }
                previews = loadPreviews(asset, file);
                if (stop.stop_requested()) return;
                if (!file.stop_requested()) break;
            }
            // The destructor waits for this thread, and posted calls end with the object
            QMetaObject::invokeMethod(
                this,
                [this, stop, id = asset.id, path = asset.filePath, effProfile, previews = std::move(previews)]() mutable {
                    const auto it = extrasById_.find(id);
                    if (stop.stop_requested() || it == extrasById_.end() ||
                        it->second.file != path || it->second.renderedProfile != effProfile) return;
                    it->second.thumbnailUrl = std::move(previews.thumbnailUrl);
                    it->second.normalizedPeaks = std::move(previews.normalizedPeaks);
                    if (!previewTimer_.isActive()) previewTimer_.start();
                },
                Qt::QueuedConnection);
        });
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
        job.asset.folderId = request.folderId;
        job.request = std::move(request);

        Previews previews = loadPreviews(job.asset, stopToken);
        job.thumbnailUrl = std::move(previews.thumbnailUrl);
        job.normalizedPeaks = std::move(previews.normalizedPeaks);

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
    ImportRequest& request = completed.request;
    if (request.prepare) {
        request.prepare(completed.asset);
    }
    if (core::findMediaFolder(projectController_.project(), completed.asset.folderId) == nullptr) {
        completed.asset.folderId = core::MediaFolderId{}; // Removed meanwhile
    }
    extras.file = completed.asset.filePath;
    extras.renderedProfile = core::resolveAssetInputColorProfile(completed.asset);
    extrasById_[id] = std::move(extras);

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
    {
        std::scoped_lock lock(restoreMutex_);
        restorePaused_ = active;
        if (active) restoringFile_.request_stop(); // Starts again with this file afterwards
    }
    restoreCv_.notify_all();
}

void MediaBinModel::syncFromProject() {
    restorePreviews();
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
