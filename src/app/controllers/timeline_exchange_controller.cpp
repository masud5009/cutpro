#include "controllers/timeline_exchange_controller.h"

#include "controllers/export_options_model.h"

#include <cutpro/core/commands/command.h>
#include <cutpro/core/commands/nesting_commands.h>
#include <cutpro/core/commands/project_commands.h>
#include <cutpro/media/probe/media_prober.h>

#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QVariantMap>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <set>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <variant>

namespace cutpro::app {

namespace {

namespace fs = std::filesystem;

[[nodiscard]] fs::path toFsPath(const QString& s) {
    const QByteArray u8 = s.trimmed().toUtf8();
    return fs::path(std::u8string(u8.begin(), u8.end()));
}

[[nodiscard]] QString fromFsPath(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return QDir::toNativeSeparators(QString::fromUtf8(
        reinterpret_cast<const char*>(u8.data()), static_cast<qsizetype>(u8.size())));
}

[[nodiscard]] QString fromStdString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

[[nodiscard]] QString sanitizeFileStem(const QString& title, const QString& fallback) {
    QString name = title.trimmed();
    static const QRegularExpression kBad(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]"));
    name.remove(kBad);
    name.replace(QLatin1Char(' '), QLatin1Char('_'));
    while (name.endsWith(QLatin1Char('.'))) name.chop(1);
    return name.isEmpty() ? fallback : name.left(100);
}

[[nodiscard]] std::string normalizedPathKey(const fs::path& p) {
    if (p.empty()) return {};
    std::error_code ec;
    fs::path abs = p.is_absolute() ? p : fs::absolute(p, ec);
    if (ec || abs.empty()) abs = p;
    abs = abs.lexically_normal();
    abs.make_preferred();
    const std::u8string u8 = abs.u8string();
    QString q = QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                                  static_cast<qsizetype>(u8.size()));
#ifdef _WIN32
    q = q.toLower();
#endif
    return q.toUtf8().toStdString();
}

[[nodiscard]] QVariantList reportToVariantList(const core::InterchangeReport& report) {
    QVariantList list;
    for (const auto& item : report.items) {
        list.push_back(QVariantMap{
            {QStringLiteral("category"), fromStdString(item.category)},
            {QStringLiteral("detail"), fromStdString(item.detail)},
        });
    }
    return list;
}

} // namespace

TimelineExchangeController::TimelineExchangeController(
    ProjectController& projectController,
    PlaybackController& playbackController,
    ProjectFilesController& projectFilesController,
    QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      playbackController_(playbackController),
      projectFilesController_(projectFilesController) {
    worker_.setMaxThreadCount(1);

    connect(&playbackController_, &PlaybackController::playbackStateChanged, this,
            [this](bool playing) { playing_.store(playing, std::memory_order_release); });
    connect(&projectController_, &ProjectController::projectReset, this, [this]() {
        ++projectEpoch_;
        refreshExportInspection();
    });
    connect(&projectController_, &ProjectController::projectMutated, this, [this]() {
        refreshExportInspection();
    });
    connect(&projectController_, &ProjectController::activeSequenceChanged, this, [this]() {
        refreshExportInspection();
    });

    refreshDefaultExportPath();
    refreshExportInspection();
}

TimelineExchangeController::~TimelineExchangeController() {
    shutdown();
}

void TimelineExchangeController::shutdown() {
    if (shutDown_) return;
    shutDown_ = true;
    stopSource_.request_stop();
    worker_.clear();
    worker_.waitForDone();
}

void TimelineExchangeController::cancel() {
    if (busy_) {
        stopSource_.request_stop();
        setStatus(QStringLiteral("Cancelling..."), false);
    }
}

void TimelineExchangeController::setStatus(const QString& text, bool isError) {
    if (statusText_ != text || statusIsError_ != isError) {
        statusText_ = text;
        statusIsError_ = isError;
        Q_EMIT statusChanged();
    }
}

// ===============================================================================================
// Export Configuration & Execution
// ===============================================================================================

void TimelineExchangeController::prepareExport() {
    if (busy_) return;
    hasExportOverwriteConflict_ = false;
    finishedExportFile_.clear();
    setStatus({}, false);
    refreshDefaultExportPath();
    refreshExportInspection();
    Q_EMIT exportStateChanged();
}

void TimelineExchangeController::setExportFormat(int fmt) {
    const auto next = (fmt == 1) ? core::TimelineInterchangeFormat::Cmx3600Edl
                                 : core::TimelineInterchangeFormat::Fcp7Xml;
    if (exportFormat_ == next) return;
    exportFormat_ = next;
    hasExportOverwriteConflict_ = false;
    finishedExportFile_.clear();
    syncExportExtension();
    refreshExportInspection();
    Q_EMIT exportStateChanged();
}

void TimelineExchangeController::setExportDropFrame(bool on) {
    if (exportDropFrame_ == on) return;
    exportDropFrame_ = on;
    refreshExportInspection();
}

bool TimelineExchangeController::canChooseDropFrame() const noexcept {
    const core::Sequence* seq = projectController_.activeSequence();
    return seq != nullptr && core::supportsDropFrame(seq->frameRate);
}

QString TimelineExchangeController::exportExtension() const {
    return (exportFormat_ == core::TimelineInterchangeFormat::Cmx3600Edl)
               ? QStringLiteral(".edl")
               : QStringLiteral(".xml");
}

QString TimelineExchangeController::sequenceSummary() const {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return QStringLiteral("No active sequence");
    }
    std::size_t clipCount = 0;
    for (const auto& t : seq->tracks) {
        clipCount += t.clips.size();
    }
    return QStringLiteral("%1  •  %2 x %3  •  %4 fps  •  %5 %6")
        .arg(fromStdString(seq->name))
        .arg(seq->width)
        .arg(seq->height)
        .arg(frameRateText(seq->frameRate))
        .arg(clipCount)
        .arg(clipCount == 1 ? QStringLiteral("clip") : QStringLiteral("clips"));
}

void TimelineExchangeController::setExportFilePath(const QString& path) {
    if (exportFilePath_ == path) return;
    exportFilePath_ = path;
    if (hasExportOverwriteConflict_) {
        hasExportOverwriteConflict_ = false;
        Q_EMIT exportStateChanged();
    }
    Q_EMIT exportPathChanged();
}

void TimelineExchangeController::setExportFileUrl(const QUrl& fileUrl) {
    QString local = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (local.trimmed().isEmpty()) return;
    const QString ext = exportExtension();
    if (!local.endsWith(ext, Qt::CaseInsensitive)) {
        local += ext;
    }
    setExportFilePath(QDir::toNativeSeparators(local));
}

void TimelineExchangeController::clearExportOverwriteConflict() {
    if (hasExportOverwriteConflict_) {
        hasExportOverwriteConflict_ = false;
        setStatus({}, false);
        Q_EMIT exportStateChanged();
    }
}

void TimelineExchangeController::refreshDefaultExportPath() {
    QString baseDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (baseDir.isEmpty()) {
        baseDir = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    }
    if (baseDir.isEmpty()) {
        baseDir = QDir::tempPath();
    }
    const core::Sequence* seq = projectController_.activeSequence();
    const QString seqName =
        (seq != nullptr && !seq->name.empty()) ? fromStdString(seq->name)
                                               : projectController_.projectName();
    const QString stem = sanitizeFileStem(seqName, QStringLiteral("Timeline"));
    const QString full = QDir(baseDir).filePath(stem + exportExtension());
    setExportFilePath(QDir::toNativeSeparators(full));
}

void TimelineExchangeController::syncExportExtension() {
    if (exportFilePath_.trimmed().isEmpty()) {
        refreshDefaultExportPath();
        return;
    }
    const QFileInfo fi(exportFilePath_);
    const QString ext = exportExtension();
    if (QLatin1Char('.') + fi.suffix().toLower() == ext) {
        return;
    }
    const QString updated = QDir(fi.absolutePath()).filePath(fi.completeBaseName() + ext);
    setExportFilePath(QDir::toNativeSeparators(updated));
}

void TimelineExchangeController::refreshExportInspection() {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        exportReportItems_.clear();
        Q_EMIT exportConfigChanged();
        return;
    }
    core::TimelineExportOptions opts;
    opts.format = exportFormat_;
    opts.dropFrame = exportDropFrame_;
    if (auto res = core::inspectSequenceForInterchange(projectController_.project(), seq->id, opts);
        res.hasValue()) {
        exportReportItems_ = reportToVariantList(res.value());
    } else {
        exportReportItems_.clear();
    }
    Q_EMIT exportConfigChanged();
}

bool TimelineExchangeController::startExport(bool allowOverwrite) {
    if (busy_ || shutDown_) return false;

    const core::Sequence* activeSeq = projectController_.activeSequence();
    if (activeSeq == nullptr) {
        setStatus(QStringLiteral("No active sequence to export."), true);
        return false;
    }
    const fs::path outPath = toFsPath(exportFilePath_);
    if (outPath.empty()) {
        setStatus(QStringLiteral("Choose where to save the timeline file."), true);
        return false;
    }

    hasExportOverwriteConflict_ = false;
    finishedExportFile_.clear();
    busy_ = true;
    stopSource_ = std::stop_source();
    setStatus(QStringLiteral("Writing timeline file..."), false);
    Q_EMIT busyChanged();
    Q_EMIT exportStateChanged();

    core::Project projectCopy = projectController_.project();
    const core::SequenceId seqId = activeSeq->id;
    core::TimelineExportOptions opts;
    opts.format = exportFormat_;
    opts.dropFrame = exportDropFrame_;
    const auto stop = stopSource_.get_token();
    QPointer<TimelineExchangeController> self(this);

    worker_.start([this, self, projectCopy = std::move(projectCopy), seqId, opts, outPath,
                   allowOverwrite, stop]() {
        if (playing_.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        if (stop.stop_requested()) {
            QMetaObject::invokeMethod(
                self,
                [self]() {
                    if (!self) return;
                    self->busy_ = false;
                    self->setStatus(QStringLiteral("Cancelled"), false);
                    Q_EMIT self->busyChanged();
                },
                Qt::QueuedConnection);
            return;
        }

        auto pkgRes = core::exportSequenceToInterchange(projectCopy, seqId, opts);
        core::Result<std::vector<fs::path>> saveRes =
            pkgRes.hasValue()
                ? core::saveTimelineInterchangeFiles(pkgRes.value(), outPath, allowOverwrite)
                : core::Err(pkgRes.error().code, pkgRes.error().message);

        QMetaObject::invokeMethod(
            self,
            [self, saveRes = std::move(saveRes)]() {
                if (!self || self->shutDown_) return;
                self->busy_ = false;
                Q_EMIT self->busyChanged();

                if (!saveRes.hasValue()) {
                    if (saveRes.error().code == core::ErrorCode::AlreadyExists) {
                        self->hasExportOverwriteConflict_ = true;
                    }
                    const QString errMsg = fromStdString(saveRes.error().message);
                    self->setStatus(errMsg, true);
                    Q_EMIT self->exportStateChanged();
                    Q_EMIT self->exportFinished(false, QString(), errMsg);
                    return;
                }

                const auto& written = saveRes.value();
                const QString primaryStr =
                    written.empty() ? QString() : fromFsPath(written.front());
                self->finishedExportFile_ = primaryStr;
                const QString okMsg =
                    written.size() <= 1
                        ? QStringLiteral("Exported timeline to %1")
                              .arg(QFileInfo(primaryStr).fileName())
                        : QStringLiteral("Exported %1 EDL track files starting with %2")
                              .arg(written.size())
                              .arg(QFileInfo(primaryStr).fileName());
                self->setStatus(okMsg, false);
                self->projectController_.setStatusMessage(okMsg);
                Q_EMIT self->exportStateChanged();
                Q_EMIT self->exportFinished(true, primaryStr, okMsg);
            },
            Qt::QueuedConnection);
    });

    return true;
}

// ===============================================================================================
// Import Configuration & Execution
// ===============================================================================================

void TimelineExchangeController::prepareImport() {
    if (busy_) return;
    importSucceeded_ = false;
    importedSequenceId_.clear();
    importedSequenceSummary_.clear();
    importReportItems_.clear();
    importedMissingCount_ = 0;
    setStatus({}, false);
    Q_EMIT importStateChanged();
}

void TimelineExchangeController::setImportFilePath(const QString& path) {
    if (importFilePath_ == path) return;
    importFilePath_ = path;
    importSucceeded_ = false;
    importedSequenceId_.clear();
    importedSequenceSummary_.clear();
    importReportItems_.clear();
    importedMissingCount_ = 0;
    setStatus({}, false);
    Q_EMIT importConfigChanged();
    Q_EMIT importStateChanged();
}

void TimelineExchangeController::setImportFileUrl(const QUrl& fileUrl) {
    const QString local = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (!local.trimmed().isEmpty()) {
        setImportFilePath(QDir::toNativeSeparators(local.trimmed()));
    }
}

bool TimelineExchangeController::isImportEdl() const noexcept {
    return importFilePath_.trimmed().endsWith(QStringLiteral(".edl"), Qt::CaseInsensitive);
}

void TimelineExchangeController::setEdlFrameRate(const QString& rateKey) {
    if (edlFrameRate_ == rateKey) return;
    edlFrameRate_ = rateKey;
    Q_EMIT importConfigChanged();
}

QVariantList TimelineExchangeController::edlFrameRateChoices() const {
    return QVariantList{
        QVariantMap{{QStringLiteral("value"), QStringLiteral("project")},
                    {QStringLiteral("label"), QStringLiteral("Same as project")}},
        QVariantMap{{QStringLiteral("value"), QStringLiteral("23.976")},
                    {QStringLiteral("label"), QStringLiteral("23.976 fps")}},
        QVariantMap{{QStringLiteral("value"), QStringLiteral("24")},
                    {QStringLiteral("label"), QStringLiteral("24 fps")}},
        QVariantMap{{QStringLiteral("value"), QStringLiteral("25")},
                    {QStringLiteral("label"), QStringLiteral("25 fps")}},
        QVariantMap{{QStringLiteral("value"), QStringLiteral("29.97")},
                    {QStringLiteral("label"), QStringLiteral("29.97 fps")}},
        QVariantMap{{QStringLiteral("value"), QStringLiteral("30")},
                    {QStringLiteral("label"), QStringLiteral("30 fps")}},
        QVariantMap{{QStringLiteral("value"), QStringLiteral("50")},
                    {QStringLiteral("label"), QStringLiteral("50 fps")}},
        QVariantMap{{QStringLiteral("value"), QStringLiteral("59.94")},
                    {QStringLiteral("label"), QStringLiteral("59.94 fps")}},
        QVariantMap{{QStringLiteral("value"), QStringLiteral("60")},
                    {QStringLiteral("label"), QStringLiteral("60 fps")}},
    };
}

void TimelineExchangeController::setEdlResolution(const QString& resKey) {
    if (edlResolution_ == resKey) return;
    edlResolution_ = resKey;
    Q_EMIT importConfigChanged();
}

QVariantList TimelineExchangeController::edlResolutionChoices() const {
    return QVariantList{
        QVariantMap{{QStringLiteral("value"), QStringLiteral("project")},
                    {QStringLiteral("label"), QStringLiteral("Same as project")}},
        QVariantMap{{QStringLiteral("value"), QStringLiteral("1920x1080")},
                    {QStringLiteral("label"), QStringLiteral("1920 x 1080 (16:9 HD)")}},
        QVariantMap{{QStringLiteral("value"), QStringLiteral("1080x1920")},
                    {QStringLiteral("label"), QStringLiteral("1080 x 1920 (9:16 Upright)")}},
        QVariantMap{{QStringLiteral("value"), QStringLiteral("3840x2160")},
                    {QStringLiteral("label"), QStringLiteral("3840 x 2160 (4K UHD)")}},
        QVariantMap{{QStringLiteral("value"), QStringLiteral("1280x720")},
                    {QStringLiteral("label"), QStringLiteral("1280 x 720 (720p)")}},
    };
}

core::Rational TimelineExchangeController::resolveChosenEdlRate() const noexcept {
    if (edlFrameRate_ == QStringLiteral("23.976")) return core::kRate23_976;
    if (edlFrameRate_ == QStringLiteral("24")) return core::kRate24;
    if (edlFrameRate_ == QStringLiteral("25")) return core::kRate25;
    if (edlFrameRate_ == QStringLiteral("29.97")) return core::kRate29_97;
    if (edlFrameRate_ == QStringLiteral("30")) return core::kRate30;
    if (edlFrameRate_ == QStringLiteral("50")) return core::kRate50;
    if (edlFrameRate_ == QStringLiteral("59.94")) return core::kRate59_94;
    if (edlFrameRate_ == QStringLiteral("60")) return core::kRate60;
    if (const core::Sequence* seq = projectController_.activeSequence()) {
        return seq->frameRate;
    }
    return core::kRate30;
}

std::pair<std::uint32_t, std::uint32_t>
TimelineExchangeController::resolveChosenEdlSize() const noexcept {
    if (edlResolution_ == QStringLiteral("1920x1080")) return {1920U, 1080U};
    if (edlResolution_ == QStringLiteral("1080x1920")) return {1080U, 1920U};
    if (edlResolution_ == QStringLiteral("3840x2160")) return {3840U, 2160U};
    if (edlResolution_ == QStringLiteral("1280x720")) return {1280U, 720U};
    if (const core::Sequence* seq = projectController_.activeSequence()) {
        return {seq->width, seq->height};
    }
    return {1920U, 1080U};
}

bool TimelineExchangeController::startImport() {
    if (busy_ || shutDown_) return false;

    const fs::path srcPath = toFsPath(importFilePath_);
    if (srcPath.empty()) {
        setStatus(QStringLiteral("Choose an .xml or .edl timeline file first."), true);
        return false;
    }

    importSucceeded_ = false;
    importedSequenceId_.clear();
    importedSequenceSummary_.clear();
    importReportItems_.clear();
    importedMissingCount_ = 0;

    core::TimelineImportOptions importOpts;
    importOpts.fallbackFrameRate = resolveChosenEdlRate();
    const auto [fw, fh] = resolveChosenEdlSize();
    importOpts.fallbackWidth = fw;
    importOpts.fallbackHeight = fh;

    // Snapshot existing project assets by normalized path so already-imported files are reused
    std::unordered_map<std::string, core::AssetId> knownAssetsByPath;
    for (const auto& [aid, asset] : projectController_.project().assets) {
        if (!asset.filePath.empty()) {
            knownAssetsByPath.emplace(normalizedPathKey(asset.filePath), aid);
        }
    }

    busy_ = true;
    stopSource_ = std::stop_source();
    const auto stop = stopSource_.get_token();
    const std::uint64_t epoch = projectEpoch_;
    setStatus(QStringLiteral("Reading timeline and checking media files..."), false);
    Q_EMIT busyChanged();
    Q_EMIT importStateChanged();

    QPointer<TimelineExchangeController> self(this);

    worker_.start([this,
                   self,
                   srcPath,
                   importOpts = std::move(importOpts),
                   knownAssetsByPath = std::move(knownAssetsByPath),
                   epoch,
                   stop]() mutable {
        struct WorkerImportResult {
            bool ok = false;
            bool cancelled = false;
            QString error;
            core::Sequence sequence;
            std::vector<core::MediaAsset> assetsToAdd;
            core::InterchangeReport report;
            int missingCount = 0;
        };

        WorkerImportResult out;
        auto parsedRes = core::loadTimelineInterchangeFile(srcPath, importOpts);
        if (!parsedRes.hasValue()) {
            out.error = fromStdString(parsedRes.error().message);
        } else if (stop.stop_requested()) {
            out.cancelled = true;
        } else {
            core::TimelineImportPackage pkg = std::move(parsedRes.value());
            const std::string stamp =
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());

            std::unordered_map<core::AssetId, core::AssetId> remappedAssetIds;
            int counter = 1;

            for (core::MediaAsset& candidate : pkg.assets) {
                if (stop.stop_requested()) {
                    out.cancelled = true;
                    break;
                }
                if (playing_.load(std::memory_order_acquire)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(15));
                }

                std::error_code existsEc;
                const bool existsOnDisk =
                    !candidate.filePath.empty() && fs::exists(candidate.filePath, existsEc);

                const std::string normKey = normalizedPathKey(candidate.filePath);
                if (!normKey.empty()) {
                    if (const auto knownIt = knownAssetsByPath.find(normKey);
                        knownIt != knownAssetsByPath.end()) {
                        remappedAssetIds.emplace(candidate.id, knownIt->second);
                        if (!existsOnDisk) {
                            ++out.missingCount;
                        }
                        continue;
                    }
                }

                const core::AssetId uniqueId{
                    "asset_tl_" + stamp + "_" + std::to_string(counter++)};
                remappedAssetIds.emplace(candidate.id, uniqueId);

                if (existsOnDisk) {
                    auto probed = media::MediaProber::probeFile(candidate.filePath, uniqueId);
                    if (probed.hasValue()) {
                        const std::string displayName = candidate.name;
                        candidate = std::move(probed->asset);
                        if (!displayName.empty()) {
                            candidate.name = displayName;
                        }
                        if (candidate.video.has_value() && candidate.video->isVfr) {
                            pkg.report.items.push_back(core::InterchangeReportItem{
                                "VFR Media",
                                "Media file '" + candidate.name +
                                    "' has a variable frame rate; cut points use exact presentation time.",
                            });
                        }
                    } else {
                        candidate.id = uniqueId;
                    }
                } else {
                    candidate.id = uniqueId;
                    ++out.missingCount;
                }

                if (!normKey.empty()) {
                    knownAssetsByPath.emplace(normKey, uniqueId);
                }
                out.assetsToAdd.push_back(std::move(candidate));
            }

            if (!out.cancelled) {
                // Remap clip, track, marker, and link IDs so they never collide with existing project IDs
                int clipCounter = 1;
                int trCounter = 1;
                std::unordered_map<core::LinkGroupId, core::LinkGroupId> linkRemap;
                int linkCounter = 1;

                for (std::size_t tIdx = 0; tIdx < pkg.sequence.tracks.size(); ++tIdx) {
                    core::Track& track = pkg.sequence.tracks[tIdx];
                    track.id = core::TrackId{
                        "trk_tl_" + stamp + "_" + std::to_string(tIdx + 1)};

                    std::unordered_map<core::ClipId, core::ClipId> clipRemap;
                    for (core::Clip& clip : track.clips) {
                        const core::ClipId oldId = clip.id;
                        const core::ClipId newId{
                            "clip_tl_" + stamp + "_" + std::to_string(clipCounter++)};
                        clipRemap.emplace(oldId, newId);
                        clip.id = newId;

                        if (auto* mediaSrc = std::get_if<core::MediaClipSource>(&clip.source)) {
                            if (const auto rIt = remappedAssetIds.find(mediaSrc->assetId);
                                rIt != remappedAssetIds.end()) {
                                mediaSrc->assetId = rIt->second;
                            }
                        }
                        if (clip.linkGroupId.has_value()) {
                            auto [lgIt, inserted] = linkRemap.try_emplace(
                                *clip.linkGroupId,
                                core::LinkGroupId{
                                    "lg_tl_" + stamp + "_" + std::to_string(linkCounter)});
                            if (inserted) ++linkCounter;
                            clip.linkGroupId = lgIt->second;
                        }
                    }

                    for (core::Transition& tr : track.transitions) {
                        tr.id = core::TransitionId{
                            "tr_tl_" + stamp + "_" + std::to_string(trCounter++)};
                        if (!tr.fromClipId.empty()) {
                            if (const auto fIt = clipRemap.find(tr.fromClipId);
                                fIt != clipRemap.end()) {
                                tr.fromClipId = fIt->second;
                            }
                        }
                        if (!tr.toClipId.empty()) {
                            if (const auto tIt = clipRemap.find(tr.toClipId);
                                tIt != clipRemap.end()) {
                                tr.toClipId = tIt->second;
                            }
                        }
                    }
                }

                for (std::size_t mIdx = 0; mIdx < pkg.sequence.markers.size(); ++mIdx) {
                    pkg.sequence.markers[mIdx].id = core::MarkerId{
                        "mk_tl_" + stamp + "_" + std::to_string(mIdx + 1)};
                }

                out.sequence = std::move(pkg.sequence);
                out.report = std::move(pkg.report);
                out.ok = true;
            }
        }

        QMetaObject::invokeMethod(
            self,
            [self, epoch, out = std::move(out)]() mutable {
                if (!self || self->shutDown_) return;
                self->busy_ = false;
                Q_EMIT self->busyChanged();

                if (out.cancelled || epoch != self->projectEpoch_) {
                    self->setStatus(QStringLiteral("Import cancelled."), false);
                    Q_EMIT self->importStateChanged();
                    return;
                }
                if (!out.ok) {
                    self->setStatus(out.error, true);
                    Q_EMIT self->importStateChanged();
                    Q_EMIT self->importFinished(false, QString(), out.error);
                    return;
                }

                // Ensure unique SequenceId and non-conflicting display name in current project
                const core::Project& liveProj = self->projectController_.project();
                std::string baseSeqId = "seq_imp_";
                int idNum = 1;
                while (liveProj.sequences.contains(
                    core::SequenceId{baseSeqId + std::to_string(idNum)})) {
                    ++idNum;
                }
                const core::SequenceId finalSeqId{baseSeqId + std::to_string(idNum)};
                out.sequence.id = finalSeqId;

                std::set<std::string> existingSeqNames;
                for (const auto& [_, s] : liveProj.sequences) {
                    existingSeqNames.insert(s.name);
                }
                if (out.sequence.name.empty()) {
                    out.sequence.name = "Imported Timeline";
                }
                if (existingSeqNames.contains(out.sequence.name)) {
                    const std::string stem = out.sequence.name;
                    for (int n = 2; n < 1000; ++n) {
                        const std::string candidate = stem + " (" + std::to_string(n) + ")";
                        if (!existingSeqNames.contains(candidate)) {
                            out.sequence.name = candidate;
                            break;
                        }
                    }
                }

                std::size_t importedClips = 0;
                for (const auto& t : out.sequence.tracks) {
                    importedClips += t.clips.size();
                }
                const QString summary =
                    QStringLiteral("%1  •  %2 x %3  •  %4 fps  •  %5 %6")
                        .arg(fromStdString(out.sequence.name))
                        .arg(out.sequence.width)
                        .arg(out.sequence.height)
                        .arg(frameRateText(out.sequence.frameRate))
                        .arg(importedClips)
                        .arg(importedClips == 1 ? QStringLiteral("clip") : QStringLiteral("clips"));

                // Apply as a SINGLE undoable step via ProjectController::executeCommand!
                auto macro = std::make_unique<core::MacroCommand>(
                    "Import Timeline: " + out.sequence.name);
                for (core::MediaAsset& asset : out.assetsToAdd) {
                    macro->addCommand(std::make_unique<core::AddAssetCommand>(std::move(asset)));
                }
                macro->addCommand(std::make_unique<core::CreateSequenceCommand>(
                    std::move(out.sequence), /*makeActive=*/true));

                if (!self->projectController_.executeCommand(std::move(macro))) {
                    const QString err = self->projectController_.statusMessage();
                    self->setStatus(err, true);
                    Q_EMIT self->importStateChanged();
                    Q_EMIT self->importFinished(false, QString(), err);
                    return;
                }

                // Trigger missing-files scan so MissingFilesDialog & MediaBinModel reflect missing media
                self->projectFilesController_.check();

                self->importSucceeded_ = true;
                self->importedSequenceId_ = fromStdString(finalSeqId.value());
                self->importedSequenceSummary_ = summary;
                self->importReportItems_ = reportToVariantList(out.report);
                self->importedMissingCount_ = out.missingCount;

                const QString doneMsg =
                    out.missingCount > 0
                        ? QStringLiteral("Imported sequence (%1 missing %2).")
                              .arg(out.missingCount)
                              .arg(out.missingCount == 1 ? QStringLiteral("file")
                                                         : QStringLiteral("files"))
                        : QStringLiteral("Imported sequence successfully.");
                self->setStatus(doneMsg, false);
                self->projectController_.setStatusMessage(doneMsg);
                Q_EMIT self->importStateChanged();
                Q_EMIT self->importFinished(true, self->importedSequenceId_, doneMsg);
            },
            Qt::QueuedConnection);
    });

    return true;
}

} // namespace cutpro::app
