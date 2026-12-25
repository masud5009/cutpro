#include "controllers/color_match_controller.h"

#include <cutpro/core/commands/color_grade_commands.h>
#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/core/timeline/source_edit.h>
#include <cutpro/media/probe/media_prober.h>

#include <QImage>
#include <QMetaObject>
#include <QPointer>
#include <QQuickImageProvider>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <sstream>
#include <utility>

namespace cutpro::app {

namespace {

namespace fs = std::filesystem;

[[nodiscard]] fs::path qStringToPath(const QString& text) {
    return fs::path(text.trimmed().toStdU16String());
}

[[nodiscard]] QString pathToQString(const fs::path& p) {
    return QString::fromStdU16String(p.u16string());
}

[[nodiscard]] std::string pathToUtf8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] QString formatShortTime(double seconds) {
    const double s = std::max(0.0, seconds);
    const int mins = static_cast<int>(s) / 60;
    const double rem = s - static_cast<double>(mins * 60);
    return QStringLiteral("%1:%2")
        .arg(mins)
        .arg(rem, rem < 10.0 ? 4 : 4, 'f', 1, QLatin1Char('0'));
}

[[nodiscard]] std::string buildClipSampleCacheKey(const core::Clip& clip,
                                                  const fs::path& path,
                                                  core::MediaKind kind,
                                                  core::EvaluatedInputColor inputColor) {
    std::ostringstream oss;
    oss << clip.id.value() << "|" << pathToUtf8(path) << "|" << static_cast<int>(kind) << "|"
        << clip.sourceIn.value() << "/" << clip.sourceIn.rate().num << ":"
        << clip.sourceIn.rate().den << "|" << clip.duration.value() << "/"
        << clip.duration.rate().num << ":" << clip.duration.rate().den << "|"
        << static_cast<int>(clip.timeRemap.mode) << "|" << clip.timeRemap.rate << "|"
        << clip.timeRemap.reverse << "|" << clip.timeRemap.speedCurve.keyframeCount() << "|ic="
        << core::toString(inputColor.profile) << ":" << inputColor.exposureEv;
    return oss.str();
}

[[nodiscard]] QImage renderColorMatchPreviewQImage(const core::ColorMatchFrame& frame,
                                                   const core::ColorGrade* optionalGrade,
                                                   const core::CubeLut* optionalLut,
                                                   const core::RationalTime& localTime) {
    if (!frame.valid()) {
        return {};
    }

    const core::ColorMatchFrame graded =
        (optionalGrade != nullptr)
            ? core::evaluateGradeOnColorMatchFrame(frame, *optionalGrade, optionalLut, localTime)
            : frame;
    if (!graded.valid()) {
        return {};
    }

    QImage img(static_cast<int>(graded.width),
               static_cast<int>(graded.height),
               QImage::Format_RGBA8888);
    const bool hasAlpha = !graded.alpha.empty();

    for (std::uint32_t y = 0; y < graded.height; ++y) {
        std::uint8_t* dst = img.scanLine(static_cast<int>(y));
        const std::size_t rowOff = static_cast<std::size_t>(y) * graded.width;
        for (std::uint32_t x = 0; x < graded.width; ++x) {
            const std::size_t idx = rowOff + x;
            core::Vec3 c = graded.rgb[idx];
            if (hasAlpha) {
                const float a = std::clamp(graded.alpha[idx], 0.0f, 1.0f);
                const float checker = (((x / 8U) + (y / 8U)) % 2U == 0U) ? 0.11f : 0.16f;
                c.x = c.x * a + checker * (1.0f - a);
                c.y = c.y * a + checker * (1.0f - a);
                c.z = c.z * a + checker * (1.0f - a);
            }
            dst[x * 4U + 0U] = static_cast<std::uint8_t>(
                std::clamp(std::lround(std::clamp(c.x, 0.0f, 1.0f) * 255.0f), 0L, 255L));
            dst[x * 4U + 1U] = static_cast<std::uint8_t>(
                std::clamp(std::lround(std::clamp(c.y, 0.0f, 1.0f) * 255.0f), 0L, 255L));
            dst[x * 4U + 2U] = static_cast<std::uint8_t>(
                std::clamp(std::lround(std::clamp(c.z, 0.0f, 1.0f) * 255.0f), 0L, 255L));
            dst[x * 4U + 3U] = 255U;
        }
    }
    return img;
}

class ColorMatchImageProvider final : public QQuickImageProvider {
public:
    explicit ColorMatchImageProvider(
        std::shared_ptr<ColorMatchController::SharedPreviewImages> shared)
        : QQuickImageProvider(QQuickImageProvider::Image), shared_(std::move(shared)) {}

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override {
        (void)requestedSize;
        const QString kind = id.section(QLatin1Char('?'), 0, 0);

        core::ColorMatchFrame frame;
        core::ColorGrade grade;
        std::shared_ptr<const core::CubeLut> lut;
        core::RationalTime localTime{0, core::Rational{1, 1}};
        bool evalGrade = false;

        {
            std::lock_guard<std::mutex> lock(shared_->mutex);
            if (kind == QStringLiteral("ref")) {
                frame = shared_->refFrame;
            } else if (kind == QStringLiteral("original")) {
                frame = shared_->targetUngradedFrame;
                grade = shared_->targetExistingGrade;
                lut = shared_->targetExistingLut;
                localTime = shared_->targetLocalTime;
                evalGrade = true;
            } else {
                frame = shared_->targetUngradedFrame;
                grade = shared_->targetCandidateGrade;
                lut = shared_->targetCandidateLut;
                localTime = shared_->targetLocalTime;
                evalGrade = true;
            }
        }

        QImage img = renderColorMatchPreviewQImage(
            frame, evalGrade ? &grade : nullptr, lut.get(), localTime);
        if (size != nullptr) {
            *size = img.size();
        }
        return img;
    }

private:
    std::shared_ptr<ColorMatchController::SharedPreviewImages> shared_;
};

[[nodiscard]] QString clipDisplayName(const core::Clip& clip, const core::MediaAsset& asset) {
    if (!clip.name.empty()) {
        return QString::fromStdString(clip.name);
    }
    if (!asset.name.empty()) {
        return QString::fromStdString(asset.name);
    }
    return pathToQString(asset.filePath.filename());
}

} // namespace

ColorMatchController::ColorMatchController(ProjectController& projectController,
                                           PlaybackController& playbackController,
                                           TimelineController& timelineController,
                                           QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      playbackController_(playbackController),
      timelineController_(timelineController) {
    connect(&timelineController_, &TimelineController::selectionChanged, this, [this] {
        if (comparing_) {
            if (!canMatch()) {
                closeMatching();
                return;
            }
            startAnalysisIfReady();
        } else {
            setStatus({}, false);
        }
        Q_EMIT stateChanged();
    });

    connect(&projectController_, &ProjectController::projectMutated, this, [this] {
        if (comparing_) {
            if (!canMatch()) {
                closeMatching();
                return;
            }
            startAnalysisIfReady();
        }
        Q_EMIT stateChanged();
    });

    connect(&projectController_, &ProjectController::activeSequenceChanged, this, [this] {
        closeMatching();
        Q_EMIT stateChanged();
    });

    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        closeMatching();
        cachedRefKey_.clear();
        cachedRefAnalysis_.reset();
        cachedExternalPictureAsset_.reset();
        cachedTargetLru_.clear();
        setStatus({}, false);
        Q_EMIT stateChanged();
    });

    connect(&playbackController_, &PlaybackController::playheadChanged, this, [this] {
        if (comparing_ && referenceMode_ == TimelineClip) {
            Q_EMIT stateChanged();
        }
    });
}

ColorMatchController::~ColorMatchController() {
    shutdown();
}

void ColorMatchController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    activeJobStop_.request_stop();
    {
        std::lock_guard<std::mutex> lock(workerMutex_);
        pendingJob_.reset();
    }
    if (workerThread_.joinable()) {
        workerThread_.request_stop();
        workerCv_.notify_all();
        workerThread_.join();
    }
}

QQuickImageProvider* ColorMatchController::createImageProvider() const {
    return std::make_unique<ColorMatchImageProvider>(sharedPreviews_).release();
}

std::vector<ColorMatchController::VisualClipEntry>
ColorMatchController::selectedTargetEntries() const {
    std::vector<VisualClipEntry> out;
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return out;
    }

    const QStringList selectedIds = timelineController_.selectedClipIds();
    const auto& assets = projectController_.project().assets;

    std::vector<VisualClipEntry> rawSelected;
    for (const QString& qid : selectedIds) {
        const std::string id = qid.toStdString();
        for (const core::Track& tr : seq->tracks) {
            if (tr.type == core::TrackType::Audio || tr.locked) {
                continue;
            }
            for (const core::Clip& c : tr.clips) {
                if (c.id.value() != id) {
                    continue;
                }
                const auto* ms = std::get_if<core::MediaClipSource>(&c.source);
                if (ms == nullptr) {
                    continue;
                }
                const auto aIt = assets.find(ms->assetId);
                if (aIt == assets.end() || !aIt->second.video.has_value() ||
                    aIt->second.filePath.empty()) {
                    continue;
                }
                rawSelected.push_back(VisualClipEntry{&tr, &c, &aIt->second});
            }
        }
    }

    // When multiple visual clips are selected and one of them is the chosen timeline reference
    // clip, keep the reference clip untouched and match all the other selected clips to it.
    if (comparing_ && referenceMode_ == TimelineClip && !referenceClipId_.isEmpty() &&
        rawSelected.size() > 1U) {
        const std::string refId = referenceClipId_.toStdString();
        for (const VisualClipEntry& e : rawSelected) {
            if (e.clip->id.value() != refId) {
                out.push_back(e);
            }
        }
        if (!out.empty()) {
            return out;
        }
    }

    return rawSelected;
}

std::optional<ColorMatchController::VisualClipEntry>
ColorMatchController::findVisualMediaClip(const QString& clipId) const {
    const core::Sequence* seq = projectController_.activeSequence();
    const std::string id = clipId.toStdString();
    if (seq == nullptr || id.empty()) {
        return std::nullopt;
    }
    const auto& assets = projectController_.project().assets;
    for (const core::Track& tr : seq->tracks) {
        if (tr.type == core::TrackType::Audio) {
            continue;
        }
        for (const core::Clip& c : tr.clips) {
            if (c.id.value() == id) {
                const auto* ms = std::get_if<core::MediaClipSource>(&c.source);
                if (ms == nullptr) {
                    return std::nullopt;
                }
                const auto aIt = assets.find(ms->assetId);
                if (aIt == assets.end() || !aIt->second.video.has_value() ||
                    aIt->second.filePath.empty()) {
                    return std::nullopt;
                }
                return VisualClipEntry{&tr, &c, &aIt->second};
            }
        }
    }
    return std::nullopt;
}

bool ColorMatchController::canMatch() const {
    return !selectedTargetEntries().empty();
}

void ColorMatchController::setComparing(bool on) {
    if (on) {
        startMatching();
    } else {
        closeMatching();
    }
}

void ColorMatchController::startMatching() {
    if (!canMatch()) {
        setStatus(QStringLiteral("Select an unlocked video or image clip first."), true);
        return;
    }
    setStatus({}, false);
    showOriginalInPreview_ = false;
    if (!comparing_) {
        comparing_ = true;
    }
    pickDefaultReferenceIfEmpty();
    Q_EMIT stateChanged();
    startAnalysisIfReady();
}

void ColorMatchController::closeMatching() {
    const bool wasComparing = comparing_;
    const bool wasBusy = busy_;
    comparing_ = false;
    showOriginalInPreview_ = false;

    activeJobStop_.request_stop();
    {
        std::lock_guard<std::mutex> lock(workerMutex_);
        pendingJob_.reset();
    }
    ++generation_;
    busy_ = false;
    progress_ = 0.0;

    clearAnalyzedState();
    cachedRefKey_.clear();
    cachedRefAnalysis_.reset();
    cachedExternalPictureAsset_.reset();
    cachedTargetLru_.clear();

    playbackController_.clearColorMatchMonitor();

    if (wasBusy) {
        Q_EMIT statusChanged();
    }
    if (wasComparing) {
        Q_EMIT stateChanged();
        Q_EMIT previewChanged();
    }
}

void ColorMatchController::cancel() {
    const bool wasActive = comparing_ || busy_;
    closeMatching();
    if (wasActive) {
        setStatus(QStringLiteral("Match Color cancelled."), false);
    }
}

void ColorMatchController::pickDefaultReferenceIfEmpty() {
    if (hasReference()) {
        return;
    }
    const QVariantList clips = referenceClips();
    if (!clips.isEmpty()) {
        referenceMode_ = TimelineClip;
        const QVariantMap first = clips.first().toMap();
        referenceClipId_ = first.value(QStringLiteral("id")).toString();
        referenceTimeSeconds_ = first.value(QStringLiteral("durationSeconds")).toDouble() * 0.5;
        (void)usePlayheadForReferenceTime();
        return;
    }
    const QVariantList pics = projectPictures();
    if (!pics.isEmpty()) {
        referenceMode_ = StillPicture;
        referencePictureAssetId_ = pics.first().toMap().value(QStringLiteral("id")).toString();
        referencePictureFile_.clear();
    } else {
        referenceMode_ = StillPicture;
    }
}

void ColorMatchController::setReferenceMode(int mode) {
    const int clamped = (mode == StillPicture) ? StillPicture : TimelineClip;
    if (referenceMode_ == clamped) {
        return;
    }
    referenceMode_ = clamped;
    setStatus({}, false);
    if (referenceMode_ == TimelineClip && referenceClipId_.isEmpty()) {
        const QVariantList clips = referenceClips();
        if (!clips.isEmpty()) {
            const QVariantMap first = clips.first().toMap();
            referenceClipId_ = first.value(QStringLiteral("id")).toString();
            referenceTimeSeconds_ = first.value(QStringLiteral("durationSeconds")).toDouble() * 0.5;
        }
    } else if (referenceMode_ == StillPicture && referencePictureAssetId_.isEmpty() &&
               referencePictureFile_.empty()) {
        const QVariantList pics = projectPictures();
        if (!pics.isEmpty()) {
            referencePictureAssetId_ = pics.first().toMap().value(QStringLiteral("id")).toString();
        }
    }
    Q_EMIT stateChanged();
    if (comparing_) {
        startAnalysisIfReady();
    }
}

QVariantList ColorMatchController::referenceClips() const {
    QVariantList out;
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return out;
    }
    const QStringList selectedIds = timelineController_.selectedClipIds();
    int selectedVisualCount = 0;
    QString singleSelectedVisualId;
    for (const QString& qid : selectedIds) {
        if (findVisualMediaClip(qid).has_value()) {
            ++selectedVisualCount;
            singleSelectedVisualId = qid;
        }
    }

    const auto& assets = projectController_.project().assets;
    for (const core::Track& tr : seq->tracks) {
        if (tr.type == core::TrackType::Audio) {
            continue;
        }
        const QString trackName =
            tr.name.empty() ? QStringLiteral("Video") : QString::fromStdString(tr.name);
        for (const core::Clip& c : tr.clips) {
            const auto* ms = std::get_if<core::MediaClipSource>(&c.source);
            if (ms == nullptr) {
                continue;
            }
            const auto aIt = assets.find(ms->assetId);
            if (aIt == assets.end() || !aIt->second.video.has_value() ||
                aIt->second.filePath.empty()) {
                continue;
            }
            const QString id = QString::fromStdString(c.id.value());
            if (selectedVisualCount == 1 && id == singleSelectedVisualId) {
                continue; // Exclude sole selected clip in UI picker ("another clip on the timeline")
            }

            const QString name = clipDisplayName(c, aIt->second);
            const double startSec = c.timelineStart.toSecondsDouble();
            const double durSec = c.duration.toSecondsDouble();
            const QString label = QStringLiteral("%1 · %2 (%3)")
                                      .arg(trackName, name, formatShortTime(startSec));
            out.push_back(QVariantMap{
                {QStringLiteral("id"), id},
                {QStringLiteral("name"), name},
                {QStringLiteral("trackName"), trackName},
                {QStringLiteral("timelineStartSeconds"), startSec},
                {QStringLiteral("durationSeconds"), durSec},
                {QStringLiteral("label"), label},
            });
        }
    }
    return out;
}

QVariantList ColorMatchController::projectPictures() const {
    QVariantList out;
    for (const auto& [id, asset] : projectController_.project().assets) {
        if (asset.kind != core::MediaKind::Image || !asset.video.has_value() ||
            asset.filePath.empty()) {
            continue;
        }
        const QString name = asset.name.empty() ? pathToQString(asset.filePath.filename())
                                                : QString::fromStdString(asset.name);
        out.push_back(QVariantMap{
            {QStringLiteral("id"), QString::fromStdString(id.value())},
            {QStringLiteral("name"), name},
        });
    }
    std::sort(out.begin(), out.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap().value(QStringLiteral("name")).toString().compare(
                   b.toMap().value(QStringLiteral("name")).toString(), Qt::CaseInsensitive) < 0;
    });
    return out;
}

bool ColorMatchController::selectReferenceClip(const QString& clipId, double atLocalSeconds) {
    const auto found = findVisualMediaClip(clipId);
    if (!found.has_value()) {
        return false;
    }
    referenceMode_ = TimelineClip;
    referenceClipId_ = clipId;
    const double dur = std::max(0.0, found->clip->duration.toSecondsDouble());
    if (atLocalSeconds >= 0.0 && std::isfinite(atLocalSeconds)) {
        referenceTimeSeconds_ = std::clamp(atLocalSeconds, 0.0, dur);
    } else {
        const core::RationalTime playhead = playbackController_.currentTime();
        if (playhead >= found->clip->timelineStart && playhead < found->clip->timelineRange().end()) {
            referenceTimeSeconds_ =
                std::clamp((playhead - found->clip->timelineStart).toSecondsDouble(), 0.0, dur);
        } else {
            referenceTimeSeconds_ = dur * 0.5;
        }
    }

    if (!comparing_ && canMatch()) {
        comparing_ = true;
    }
    setStatus({}, false);
    Q_EMIT stateChanged();
    if (comparing_) {
        startAnalysisIfReady();
    }
    return true;
}

void ColorMatchController::setReferenceTimeSeconds(double localSeconds) {
    const double dur = referenceDurationSeconds();
    const double clamped = std::clamp(localSeconds, 0.0, std::max(0.0, dur));
    if (std::abs(referenceTimeSeconds_ - clamped) < 1e-4) {
        return;
    }
    referenceTimeSeconds_ = clamped;
    Q_EMIT stateChanged();
    if (comparing_ && referenceMode_ == TimelineClip && hasReference()) {
        startAnalysisIfReady();
    }
}

double ColorMatchController::referenceDurationSeconds() const {
    if (referenceMode_ != TimelineClip) {
        return 0.0;
    }
    const auto found = findVisualMediaClip(referenceClipId_);
    return found.has_value() ? std::max(0.0, found->clip->duration.toSecondsDouble()) : 0.0;
}

QString ColorMatchController::referenceTimeText() const {
    if (referenceMode_ != TimelineClip) {
        return {};
    }
    return QStringLiteral("%1 / %2")
        .arg(formatShortTime(referenceTimeSeconds_), formatShortTime(referenceDurationSeconds()));
}

bool ColorMatchController::canUsePlayheadTime() const {
    if (referenceMode_ != TimelineClip) {
        return false;
    }
    const auto found = findVisualMediaClip(referenceClipId_);
    if (!found.has_value()) {
        return false;
    }
    const core::RationalTime ph = playbackController_.currentTime();
    return ph >= found->clip->timelineStart && ph < found->clip->timelineRange().end();
}

bool ColorMatchController::usePlayheadForReferenceTime() {
    if (!canUsePlayheadTime()) {
        return false;
    }
    const auto found = findVisualMediaClip(referenceClipId_);
    setReferenceTimeSeconds((playbackController_.currentTime() - found->clip->timelineStart)
                                .toSecondsDouble());
    return true;
}

bool ColorMatchController::selectProjectPicture(const QString& assetId) {
    const auto& assets = projectController_.project().assets;
    const auto it = assets.find(core::AssetId{assetId.toStdString()});
    if (it == assets.end() || it->second.kind != core::MediaKind::Image ||
        it->second.filePath.empty()) {
        return false;
    }
    referenceMode_ = StillPicture;
    referencePictureAssetId_ = assetId;
    referencePictureFile_.clear();
    if (!comparing_ && canMatch()) {
        comparing_ = true;
    }
    setStatus({}, false);
    Q_EMIT stateChanged();
    if (comparing_) {
        startAnalysisIfReady();
    }
    return true;
}

bool ColorMatchController::chooseReferencePictureUrl(const QUrl& fileUrl) {
    return chooseReferencePicturePath(fileUrl.toLocalFile());
}

bool ColorMatchController::chooseReferencePicturePath(const QString& localPath) {
    const fs::path p = qStringToPath(localPath);
    if (p.empty()) {
        return false;
    }
    referenceMode_ = StillPicture;
    referencePictureAssetId_.clear();
    referencePictureFile_ = p;
    if (!comparing_ && canMatch()) {
        comparing_ = true;
    }
    setStatus({}, false);
    Q_EMIT stateChanged();
    if (comparing_) {
        startAnalysisIfReady();
    }
    return true;
}

QString ColorMatchController::referenceName() const {
    if (referenceMode_ == TimelineClip) {
        if (const auto found = findVisualMediaClip(referenceClipId_); found.has_value()) {
            return clipDisplayName(*found->clip, *found->asset);
        }
        return {};
    }
    if (!referencePictureAssetId_.isEmpty()) {
        const auto& assets = projectController_.project().assets;
        if (const auto it = assets.find(core::AssetId{referencePictureAssetId_.toStdString()});
            it != assets.end()) {
            return it->second.name.empty() ? pathToQString(it->second.filePath.filename())
                                           : QString::fromStdString(it->second.name);
        }
    }
    if (!referencePictureFile_.empty()) {
        return pathToQString(referencePictureFile_.filename());
    }
    return {};
}

bool ColorMatchController::hasReference() const {
    if (referenceMode_ == TimelineClip) {
        return findVisualMediaClip(referenceClipId_).has_value();
    }
    if (!referencePictureAssetId_.isEmpty()) {
        const auto& assets = projectController_.project().assets;
        const auto it = assets.find(core::AssetId{referencePictureAssetId_.toStdString()});
        return it != assets.end() && !it->second.filePath.empty();
    }
    return !referencePictureFile_.empty();
}

bool ColorMatchController::readyToApply() const noexcept {
    return comparing_ && !busy_ && activeRef_.has_value() && !solvedGrades_.empty();
}

void ColorMatchController::setShowOriginalInPreview(bool showOriginal) {
    if (showOriginalInPreview_ == showOriginal) {
        return;
    }
    showOriginalInPreview_ = showOriginal;
    syncViewportMonitor();
    Q_EMIT previewChanged();
}

void ColorMatchController::setStrength(double strength01) {
    if (!std::isfinite(strength01)) {
        return;
    }
    const float clamped = std::clamp(static_cast<float>(strength01), 0.0f, 1.0f);
    if (std::abs(strength_ - clamped) < 1e-4f) {
        return;
    }
    strength_ = clamped;
    recomputeSolvedGradesAndSyncPreview();
    Q_EMIT optionsChanged();
}

void ColorMatchController::setProtectSkinTones(bool enabled) {
    if (protectSkinTones_ == enabled) {
        return;
    }
    protectSkinTones_ = enabled;
    recomputeSolvedGradesAndSyncPreview();
    Q_EMIT optionsChanged();
}

void ColorMatchController::setKeepExistingExtras(bool keep) {
    if (keepExistingExtras_ == keep) {
        return;
    }
    keepExistingExtras_ = keep;
    recomputeSolvedGradesAndSyncPreview();
    Q_EMIT optionsChanged();
    Q_EMIT stateChanged();
}

int ColorMatchController::targetClipCount() const {
    return static_cast<int>(selectedTargetEntries().size());
}

int ColorMatchController::gradedTargetClipCount() const {
    int count = 0;
    for (const VisualClipEntry& e : selectedTargetEntries()) {
        if (core::willColorMatchOverwriteExistingGrade(e.clip->colorGrade, keepExistingExtras_)) {
            ++count;
        }
    }
    return count;
}

bool ColorMatchController::targetsHaveExtras() const {
    for (const VisualClipEntry& e : selectedTargetEntries()) {
        const core::ColorGrade& g = e.clip->colorGrade;
        if (!g.lut.lutPath.empty() || !core::isHslSecondaryIdentity(g.hslSecondary) ||
            !core::isSharpenIdentity(g.sharpen)) {
            return true;
        }
    }
    return false;
}

QString ColorMatchController::gradeOverwriteNotice() const {
    const auto targets = selectedTargetEntries();
    if (targets.empty()) {
        return {};
    }
    int overwriteCount = 0;
    bool anyExtras = false;
    for (const VisualClipEntry& e : targets) {
        if (core::willColorMatchOverwriteExistingGrade(e.clip->colorGrade, keepExistingExtras_)) {
            ++overwriteCount;
        }
        const core::ColorGrade& g = e.clip->colorGrade;
        if (!g.lut.lutPath.empty() || !core::isHslSecondaryIdentity(g.hslSecondary) ||
            !core::isSharpenIdentity(g.sharpen)) {
            anyExtras = true;
        }
    }

    if (overwriteCount == 0) {
        if (anyExtras && keepExistingExtras_) {
            return targets.size() == 1U
                       ? QStringLiteral("Existing LUT, HSL and sharpen will be kept.")
                       : QStringLiteral("Existing LUT, HSL and sharpen on selected clips will be kept.");
        }
        return {};
    }

    QString msg;
    if (targets.size() == 1U) {
        msg = QStringLiteral("This clip already has a color grade that will be changed.");
    } else if (overwriteCount == static_cast<int>(targets.size())) {
        msg = QStringLiteral("All %1 selected clips already have color grades that will be changed.")
                  .arg(overwriteCount);
    } else {
        msg = QStringLiteral("%1 of %2 selected clips already have color grades that will be changed.")
                  .arg(overwriteCount)
                  .arg(targets.size());
    }

    if (anyExtras) {
        msg += keepExistingExtras_
                   ? QStringLiteral(" LUT, HSL and sharpen will be kept.")
                   : QStringLiteral(" LUT, HSL and sharpen will also be replaced.");
    }
    return msg;
}

QString ColorMatchController::targetSummaryText() const {
    const auto targets = selectedTargetEntries();
    if (targets.empty()) {
        return QStringLiteral("No clip selected");
    }
    if (targets.size() == 1U) {
        return clipDisplayName(*targets.front().clip, *targets.front().asset);
    }
    return QStringLiteral("%1 selected clips (analyzed separately)").arg(targets.size());
}

QString ColorMatchController::referencePreviewUrl() const {
    if (!activeRef_.has_value() || !activeRef_->previewFrame.valid()) {
        return {};
    }
    return QStringLiteral("image://colormatch/ref?%1").arg(previewRevision_);
}

QString ColorMatchController::currentPreviewUrl() const {
    if (activeTargets_.empty() || !activeTargets_.front().analysis.previewFrame.valid()) {
        return {};
    }
    const QString mode =
        showOriginalInPreview_ ? QStringLiteral("original") : QStringLiteral("matched");
    return QStringLiteral("image://colormatch/%1?%2").arg(mode).arg(previewRevision_);
}

std::optional<core::ColorGrade> ColorMatchController::candidateGradeForClip(
    const QString& clipId) const {
    const auto it = solvedGrades_.find(clipId.toStdString());
    if (it == solvedGrades_.end()) {
        return std::nullopt;
    }
    return it->second;
}

void ColorMatchController::clearAnalyzedState() {
    analyzedSequenceId_ = {};
    activeRef_.reset();
    activeExternalPictureAsset_.reset();
    activeTargets_.clear();
    solvedGrades_.clear();
    {
        std::lock_guard<std::mutex> lock(sharedPreviews_->mutex);
        sharedPreviews_->refFrame = {};
        sharedPreviews_->targetUngradedFrame = {};
        sharedPreviews_->targetExistingGrade = {};
        sharedPreviews_->targetExistingLut.reset();
        sharedPreviews_->targetCandidateGrade = {};
        sharedPreviews_->targetCandidateLut.reset();
    }
}

void ColorMatchController::setStatus(const QString& text, bool isError) {
    if (statusText_ != text || statusIsError_ != isError) {
        statusText_ = text;
        statusIsError_ = isError;
        Q_EMIT statusChanged();
    }
}

void ColorMatchController::startAnalysisIfReady() {
    const auto targets = selectedTargetEntries();
    if (!comparing_ || targets.empty() || !hasReference()) {
        clearAnalyzedState();
        playbackController_.clearColorMatchMonitor();
        Q_EMIT stateChanged();
        Q_EMIT previewChanged();
        return;
    }

    ReferenceSpec refSpec;
    if (referenceMode_ == TimelineClip) {
        const auto foundRef = findVisualMediaClip(referenceClipId_);
        if (!foundRef.has_value()) {
            return;
        }
        refSpec.isPicture = false;
        refSpec.filePath = foundRef->asset->filePath;
        refSpec.mediaKind = foundRef->asset->kind;
        refSpec.clip = *foundRef->clip;
        refSpec.inputColor =
            core::resolveClipInputColor(foundRef->asset, foundRef->clip->inputColor);
        const auto focusUs = static_cast<std::int64_t>(
            std::llround(std::max(0.0, referenceTimeSeconds_) * 1000000.0));
        refSpec.focusLocalTime = core::RationalTime{focusUs, core::Rational{1000000, 1}};

        std::ostringstream rk;
        rk << "clip|"
           << buildClipSampleCacheKey(
                  refSpec.clip, refSpec.filePath, refSpec.mediaKind, refSpec.inputColor)
           << "|t=" << std::llround(referenceTimeSeconds_ * 100.0) << "|g="
           << static_cast<int>(refSpec.clip.colorGrade.enabled) << "|"
           << refSpec.clip.colorGrade.basic.exposure << ","
           << refSpec.clip.colorGrade.basic.contrast << ","
           << refSpec.clip.colorGrade.basic.temperature << ","
           << refSpec.clip.colorGrade.basic.tint << ","
           << refSpec.clip.colorGrade.basic.saturation << "|"
           << pathToUtf8(refSpec.clip.colorGrade.lut.lutPath);
        refSpec.cacheKey = rk.str();
    } else {
        refSpec.isPicture = true;
        refSpec.mediaKind = core::MediaKind::Image;
        if (!referencePictureAssetId_.isEmpty()) {
            const auto& assets = projectController_.project().assets;
            const auto it = assets.find(core::AssetId{referencePictureAssetId_.toStdString()});
            if (it == assets.end()) {
                return;
            }
            refSpec.filePath = it->second.filePath;
            refSpec.inputColor = core::EvaluatedInputColor{
                core::resolveAssetInputColorProfile(it->second), 0.0f};
            refSpec.probeExternalPicture = false;
            refSpec.cacheKey = "assetpic|" + it->first.value() + "|" +
                               pathToUtf8(refSpec.filePath) + "|" +
                               std::string(core::toString(refSpec.inputColor.profile));
        } else {
            refSpec.filePath = referencePictureFile_;
            refSpec.probeExternalPicture = true;
            refSpec.cacheKey = "filepic|" + pathToUtf8(refSpec.filePath);
        }
    }

    const core::RationalTime playhead = playbackController_.currentTime();
    std::vector<TargetSpec> targetSpecs;
    targetSpecs.reserve(targets.size());
    for (const VisualClipEntry& e : targets) {
        TargetSpec ts;
        ts.clip = *e.clip;
        ts.filePath = e.asset->filePath;
        ts.mediaKind = e.asset->kind;
        ts.inputColor = core::resolveClipInputColor(e.asset, e.clip->inputColor);
        if (playhead >= e.clip->timelineStart && playhead < e.clip->timelineRange().end()) {
            ts.previewLocalTime = playhead - e.clip->timelineStart;
        } else {
            ts.previewLocalTime = core::RationalTime{
                e.clip->duration.value(),
                core::Rational{e.clip->duration.rate().num * 2, e.clip->duration.rate().den}};
        }
        ts.cacheKey =
            buildClipSampleCacheKey(ts.clip, ts.filePath, ts.mediaKind, ts.inputColor);
        targetSpecs.push_back(std::move(ts));
    }

    // Fast path: if both reference and every selected target clip are already analyzed in session cache!
    const bool refCached = (cachedRefKey_ == refSpec.cacheKey) && cachedRefAnalysis_.has_value() &&
                           (!refSpec.probeExternalPicture || cachedExternalPictureAsset_.has_value());
    bool allTargetsCached = refCached;
    if (allTargetsCached) {
        for (const TargetSpec& ts : targetSpecs) {
            const auto it = std::find_if(
                cachedTargetLru_.begin(), cachedTargetLru_.end(), [&](const AnalyzedTarget& at) {
                    return at.cacheKey == ts.cacheKey;
                });
            if (it == cachedTargetLru_.end()) {
                allTargetsCached = false;
                break;
            }
        }
    }

    if (allTargetsCached) {
        activeJobStop_.request_stop();
        {
            std::lock_guard<std::mutex> lock(workerMutex_);
            pendingJob_.reset();
        }
        ++generation_;
        busy_ = false;
        progress_ = 1.0;

        analyzedSequenceId_ = projectController_.activeSequenceId();
        activeRef_ = *cachedRefAnalysis_;
        activeExternalPictureAsset_ = cachedExternalPictureAsset_;
        activeTargets_.clear();
        for (const TargetSpec& ts : targetSpecs) {
            const auto it = std::find_if(
                cachedTargetLru_.begin(), cachedTargetLru_.end(), [&](const AnalyzedTarget& at) {
                    return at.cacheKey == ts.cacheKey;
                });
            activeTargets_.push_back(*it);
        }
        recomputeSolvedGradesAndSyncPreview();
        Q_EMIT statusChanged();
        Q_EMIT stateChanged();
        return;
    }

    // Cancel any previous in-flight worker job and schedule the new one
    activeJobStop_.request_stop();
    activeJobStop_ = std::stop_source{};
    const std::uint64_t gen = ++generation_;

    WorkerJob job;
    job.generation = gen;
    job.sequenceId = projectController_.activeSequenceId();
    job.refSpec = std::move(refSpec);
    if (refCached) {
        job.cachedRef = *cachedRefAnalysis_;
        job.cachedExternalAsset = cachedExternalPictureAsset_;
    }
    job.targetSpecs = std::move(targetSpecs);
    for (const AnalyzedTarget& at : cachedTargetLru_) {
        job.knownTargets.emplace(at.cacheKey, at);
    }
    job.stopToken = activeJobStop_.get_token();

    busy_ = true;
    progress_ = 0.05;
    setStatus({}, false);
    Q_EMIT statusChanged();
    Q_EMIT stateChanged();

    {
        std::lock_guard<std::mutex> lock(workerMutex_);
        if (!workerThread_.joinable() && !shutDown_) {
            workerThread_ =
                std::jthread([this](std::stop_token st) { workerLoop(std::move(st)); });
        }
        pendingJob_ = std::move(job);
    }
    workerCv_.notify_one();
}

void ColorMatchController::workerLoop(std::stop_token threadStop) {
    QPointer<ColorMatchController> self(this);

    while (!threadStop.stop_requested()) {
        std::optional<WorkerJob> jobOpt;
        {
            std::unique_lock<std::mutex> lock(workerMutex_);
            workerCv_.wait(lock, threadStop, [this] { return pendingJob_.has_value(); });
            if (threadStop.stop_requested()) {
                break;
            }
            jobOpt = std::move(pendingJob_);
            pendingJob_.reset();
        }
        if (!jobOpt.has_value()) {
            continue;
        }

        WorkerJob& job = *jobOpt;
        auto isStopped = [&]() noexcept -> bool {
            return threadStop.stop_requested() || job.stopToken.stop_requested();
        };
        auto isPlaying = [this]() noexcept -> bool { return playbackController_.isPlaying(); };

        const double totalSteps = static_cast<double>(1U + job.targetSpecs.size());
        auto postProgress = [&](double doneSteps) {
            if (isStopped()) {
                return;
            }
            const double p = std::clamp(doneSteps / std::max(1.0, totalSteps), 0.05, 0.98);
            const std::uint64_t gen = job.generation;
            QMetaObject::invokeMethod(
                this,
                [self, gen, p] {
                    if (self && self->busy_ && self->generation_ == gen) {
                        self->progress_ = p;
                        Q_EMIT self->statusChanged();
                    }
                },
                Qt::QueuedConnection);
        };

        WorkerOutput out;
        out.generation = job.generation;
        out.sequenceId = job.sequenceId;
        out.refCacheKey = job.refSpec.cacheKey;

        // 1. Analyze Reference (clip at chosen time, or still picture)
        if (job.cachedRef.has_value()) {
            out.refAnalysis = std::move(*job.cachedRef);
            out.externalPictureAsset = std::move(job.cachedExternalAsset);
        } else if (job.refSpec.isPicture) {
            if (job.refSpec.probeExternalPicture) {
                auto probed = media::MediaProber::probeFile(
                    job.refSpec.filePath, core::AssetId{"colormatch_external_pic"});
                if (!probed || !probed->asset.video.has_value()) {
                    out.errorMessage = QStringLiteral("Could not open this reference picture.");
                } else {
                    out.externalPictureAsset = std::move(probed->asset);
                }
            }
            if (out.errorMessage.isEmpty()) {
                auto picRes = media::analyzeStillPictureForColorMatch(
                    job.refSpec.filePath, isPlaying, job.stopToken, job.refSpec.inputColor);
                if (!picRes) {
                    if (picRes.error().code == core::ErrorCode::Cancelled || isStopped()) {
                        out.cancelled = true;
                    } else {
                        out.errorMessage =
                            QString::fromStdString(picRes.error().message);
                    }
                } else {
                    out.refAnalysis = std::move(picRes.value());
                }
            }
        } else {
            media::ColorMatchClipAnalysisRequest req;
            req.filePath = job.refSpec.filePath;
            req.mediaKind = job.refSpec.mediaKind;
            req.clip = job.refSpec.clip;
            req.inputColor = job.refSpec.inputColor;
            req.focusLocalTime = job.refSpec.focusLocalTime;
            req.previewLocalTime = job.refSpec.focusLocalTime;
            req.applyClipExistingGrade = true;
            req.isPlaybackActive = isPlaying;

            auto refRes = media::analyzeClipForColorMatch(req, job.stopToken);
            if (!refRes) {
                if (refRes.error().code == core::ErrorCode::Cancelled || isStopped()) {
                    out.cancelled = true;
                } else {
                    out.errorMessage = QString::fromStdString(refRes.error().message);
                }
            } else {
                out.refAnalysis = std::move(refRes.value());
            }
        }

        if (isStopped()) {
            out.cancelled = true;
        }
        postProgress(1.0);

        // 2. Analyze each target clip separately
        for (std::size_t i = 0;
             i < job.targetSpecs.size() && !out.cancelled && out.errorMessage.isEmpty();
             ++i) {
            const TargetSpec& ts = job.targetSpecs[i];
            if (const auto knownIt = job.knownTargets.find(ts.cacheKey);
                knownIt != job.knownTargets.end()) {
                out.targets.push_back(knownIt->second);
                postProgress(static_cast<double>(2U + i));
                continue;
            }

            media::ColorMatchClipAnalysisRequest req;
            req.filePath = ts.filePath;
            req.mediaKind = ts.mediaKind;
            req.clip = ts.clip;
            req.inputColor = ts.inputColor;
            req.previewLocalTime = ts.previewLocalTime;
            req.applyClipExistingGrade = false; // Always measure target's ungraded media!
            req.isPlaybackActive = isPlaying;

            auto tgtRes = media::analyzeClipForColorMatch(req, job.stopToken);
            if (!tgtRes) {
                if (tgtRes.error().code == core::ErrorCode::Cancelled || isStopped()) {
                    out.cancelled = true;
                    break;
                }
                out.errorMessage = QString::fromStdString(tgtRes.error().message);
                break;
            }

            AnalyzedTarget at;
            at.clipId = ts.clip.id;
            at.cacheKey = ts.cacheKey;
            at.analysis = std::move(tgtRes.value());
            at.previewLocalTime = ts.previewLocalTime;
            if (!ts.clip.colorGrade.lut.lutPath.empty()) {
                if (auto lutRes = core::CubeLut::parseFromFile(ts.clip.colorGrade.lut.lutPath)) {
                    at.existingLut =
                        std::make_shared<const core::CubeLut>(std::move(lutRes.value()));
                }
            }
            out.targets.push_back(std::move(at));
            postProgress(static_cast<double>(2U + i));
        }

        if (threadStop.stop_requested()) {
            break;
        }

        QMetaObject::invokeMethod(
            this,
            [self, output = std::move(out)]() mutable {
                if (self) {
                    self->finishWorkerJob(std::move(output));
                }
            },
            Qt::QueuedConnection);
    }
}

void ColorMatchController::finishWorkerJob(WorkerOutput output) {
    if (!comparing_ || output.generation != generation_) {
        return; // Stale or cancelled job
    }

    busy_ = false;
    progress_ = 1.0;

    if (output.cancelled) {
        Q_EMIT statusChanged();
        Q_EMIT stateChanged();
        return;
    }

    if (!output.errorMessage.isEmpty()) {
        clearAnalyzedState();
        playbackController_.clearColorMatchMonitor();
        setStatus(output.errorMessage, true);
        Q_EMIT statusChanged();
        Q_EMIT stateChanged();
        Q_EMIT previewChanged();
        return;
    }

    // Store in bounded session cache
    cachedRefKey_ = output.refCacheKey;
    cachedRefAnalysis_ = output.refAnalysis;
    cachedExternalPictureAsset_ = output.externalPictureAsset;
    for (const AnalyzedTarget& at : output.targets) {
        const auto existing = std::find_if(
            cachedTargetLru_.begin(), cachedTargetLru_.end(), [&](const AnalyzedTarget& e) {
                return e.cacheKey == at.cacheKey;
            });
        if (existing != cachedTargetLru_.end()) {
            cachedTargetLru_.erase(existing);
        }
        cachedTargetLru_.push_back(at);
        while (cachedTargetLru_.size() > kMaxCachedTargets) {
            cachedTargetLru_.pop_front();
        }
    }

    analyzedSequenceId_ = output.sequenceId;
    activeRef_ = std::move(output.refAnalysis);
    activeExternalPictureAsset_ = std::move(output.externalPictureAsset);
    activeTargets_ = std::move(output.targets);

    recomputeSolvedGradesAndSyncPreview();
    Q_EMIT statusChanged();
    Q_EMIT stateChanged();
}

void ColorMatchController::recomputeSolvedGradesAndSyncPreview() {
    solvedGrades_.clear();
    if (!comparing_ || !activeRef_.has_value() || activeTargets_.empty()) {
        return;
    }

    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr || projectController_.activeSequenceId() != analyzedSequenceId_) {
        return;
    }

    core::ColorMatchOptions opts;
    opts.strength = strength_;
    opts.protectSkinTones = protectSkinTones_;
    opts.keepExistingExtras = keepExistingExtras_;

    const auto currentSelected = selectedTargetEntries();
    std::unordered_map<std::string, const core::Clip*> clipById;
    for (const VisualClipEntry& e : currentSelected) {
        clipById.emplace(e.clip->id.value(), e.clip);
    }

    const AnalyzedTarget* primaryTarget = nullptr;
    const core::Clip* primaryClip = nullptr;

    for (const AnalyzedTarget& at : activeTargets_) {
        const auto cIt = clipById.find(at.clipId.value());
        if (cIt == clipById.end()) {
            continue;
        }
        const core::Clip& liveClip = *cIt->second;

        // Reload LUT if user changed LUT since analysis, else reuse cached parsed LUT
        std::shared_ptr<const core::CubeLut> lutPtr = at.existingLut;
        const core::ColorMatchResult solved = core::solveColorMatchGrade(
            activeRef_->sampleSet,
            at.analysis.sampleSet,
            liveClip.colorGrade,
            opts,
            lutPtr.get(),
            at.previewLocalTime);
        if (!solved.usable) {
            continue;
        }
        solvedGrades_.emplace(at.clipId.value(), solved.grade);
        if (primaryTarget == nullptr) {
            primaryTarget = &at;
            primaryClip = &liveClip;
        }
    }

    // Update thread-safe Color tab preview frames (`image://colormatch/...`)
    {
        std::lock_guard<std::mutex> lock(sharedPreviews_->mutex);
        sharedPreviews_->refFrame = activeRef_->previewFrame;
        if (primaryTarget != nullptr && primaryClip != nullptr) {
            sharedPreviews_->targetUngradedFrame = primaryTarget->analysis.previewFrame;
            sharedPreviews_->targetExistingGrade = primaryClip->colorGrade;
            sharedPreviews_->targetExistingLut = primaryTarget->existingLut;
            sharedPreviews_->targetCandidateGrade =
                solvedGrades_.at(primaryTarget->clipId.value());
            sharedPreviews_->targetCandidateLut =
                keepExistingExtras_ ? primaryTarget->existingLut : nullptr;
            sharedPreviews_->targetLocalTime = primaryTarget->previewLocalTime;
        } else {
            sharedPreviews_->targetUngradedFrame = {};
        }
    }
    ++previewRevision_;
    syncViewportMonitor();
    Q_EMIT previewChanged();
}

void ColorMatchController::syncViewportMonitor() {
    if (!comparing_ || !activeRef_.has_value() || solvedGrades_.empty()) {
        playbackController_.clearColorMatchMonitor();
        return;
    }

    const core::Project& proj = projectController_.project();
    const core::Sequence* seq = projectController_.activeSequence();
    const core::SequenceId seqId = projectController_.activeSequenceId();
    if (seq == nullptr) {
        playbackController_.clearColorMatchMonitor();
        return;
    }

    const std::uint64_t ver = ++monitorVersion_;

    // 1. Build left-pane Reference SequenceSnapshot
    std::shared_ptr<const core::SequenceSnapshot> refSnap;
    core::RationalTime refTime{0, seq->frameRate};
    std::string refLabel = "Reference";

    if (referenceMode_ == TimelineClip) {
        const auto foundRef = findVisualMediaClip(referenceClipId_);
        if (!foundRef.has_value()) {
            playbackController_.clearColorMatchMonitor();
            return;
        }
        core::Project refProj;
        refProj.assets = proj.assets;
        core::Sequence singleSeq;
        singleSeq.id = core::SequenceId{"colormatch_ref_seq"};
        singleSeq.name = "Reference";
        singleSeq.width = seq->width;
        singleSeq.height = seq->height;
        singleSeq.frameRate = seq->frameRate;
        singleSeq.aspectLabel = seq->aspectLabel;
        singleSeq.defaultScalingMode = seq->defaultScalingMode;
        singleSeq.background = seq->background;

        core::Track tr;
        tr.id = core::TrackId{"v_ref"};
        tr.type = core::TrackType::Video;
        core::Clip c = *foundRef->clip;
        c.timelineStart = core::RationalTime{0, seq->frameRate};
        tr.clips.push_back(std::move(c));
        singleSeq.tracks.push_back(std::move(tr));

        refProj.activeSequenceId = singleSeq.id;
        refProj.sequences.emplace(singleSeq.id, std::move(singleSeq));
        if (auto snapRes = core::SequenceSnapshot::create(refProj, *refProj.activeSequenceId, ver)) {
            refSnap = std::move(snapRes.value());
        }
        const auto us = static_cast<std::int64_t>(
            std::llround(std::max(0.0, referenceTimeSeconds_) * 1000000.0));
        refTime = core::RationalTime{us, core::Rational{1000000, 1}};
        refLabel = clipDisplayName(*foundRef->clip, *foundRef->asset).toStdString();
    } else {
        std::optional<core::MediaAsset> picAsset;
        if (!referencePictureAssetId_.isEmpty()) {
            const auto it =
                proj.assets.find(core::AssetId{referencePictureAssetId_.toStdString()});
            if (it != proj.assets.end()) {
                picAsset = it->second;
            }
        } else if (activeExternalPictureAsset_.has_value()) {
            picAsset = *activeExternalPictureAsset_;
        }
        if (picAsset.has_value()) {
            const core::Project picProj = core::makeSourceMonitor(*picAsset, seq->frameRate);
            if (auto snapRes = core::SequenceSnapshot::create(
                    picProj, core::sourceMonitorSequenceId(), ver)) {
                refSnap = std::move(snapRes.value());
            }
            refLabel = referenceName().toStdString();
        }
    }

    // 2. Build right-pane Preview SequenceSnapshot with candidate grades overlaid
    core::Project previewProj = proj;
    std::vector<core::TimeRange> targetRanges;
    core::RationalTime fallbackTime = playbackController_.currentTime();
    bool setFallback = false;

    if (!showOriginalInPreview_) {
        auto& prevSeq = previewProj.sequences.at(seqId);
        for (core::Track& tr : prevSeq.tracks) {
            if (tr.type == core::TrackType::Audio) {
                continue;
            }
            for (core::Clip& c : tr.clips) {
                if (const auto gIt = solvedGrades_.find(c.id.value());
                    gIt != solvedGrades_.end()) {
                    c.colorGrade = gIt->second;
                    targetRanges.push_back(c.timelineRange());
                    if (!setFallback) {
                        fallbackTime =
                            c.timelineStart +
                            core::RationalTime{
                                c.duration.value(),
                                core::Rational{c.duration.rate().num * 2, c.duration.rate().den}};
                        setFallback = true;
                    }
                }
            }
        }
    } else {
        for (const VisualClipEntry& e : selectedTargetEntries()) {
            targetRanges.push_back(e.clip->timelineRange());
            if (!setFallback) {
                fallbackTime =
                    e.clip->timelineStart +
                    core::RationalTime{e.clip->duration.value(),
                                       core::Rational{e.clip->duration.rate().num * 2,
                                                      e.clip->duration.rate().den}};
                setFallback = true;
            }
        }
    }

    auto prevSnapRes = core::SequenceSnapshot::create(previewProj, seqId, ver);
    if (!refSnap || !prevSnapRes) {
        playbackController_.clearColorMatchMonitor();
        return;
    }

    PlaybackController::ColorMatchMonitor mon;
    mon.reference = std::move(refSnap);
    mon.referenceTime = refTime;
    mon.referenceLabel = std::move(refLabel);
    mon.preview = std::move(prevSnapRes.value());
    mon.targetRanges = std::move(targetRanges);
    mon.fallbackPreviewTime = fallbackTime;
    mon.previewLabel = showOriginalInPreview_
                           ? (targetSummaryText().toStdString() + " (Before)")
                           : (targetSummaryText().toStdString() + " (Matched)");
    playbackController_.setColorMatchMonitor(std::move(mon));
}

bool ColorMatchController::apply() {
    if (!readyToApply()) {
        return false;
    }

    const core::SequenceId seqId = projectController_.activeSequenceId();
    const auto targets = selectedTargetEntries();
    if (targets.empty()) {
        return false;
    }

    std::vector<std::unique_ptr<core::ICommand>> cmds;
    for (const VisualClipEntry& e : targets) {
        const auto gIt = solvedGrades_.find(e.clip->id.value());
        if (gIt == solvedGrades_.end()) {
            continue;
        }
        if (gIt->second != e.clip->colorGrade) {
            cmds.push_back(std::make_unique<core::SetColorGradeCommand>(
                seqId, e.clip->id, gIt->second, std::string{}, "Match Color"));
        }
    }

    const std::size_t appliedClipCount = targets.size();
    if (cmds.empty()) {
        closeMatching();
        setStatus(QStringLiteral("Already matched. Nothing to change."), false);
        return true;
    }

    std::unique_ptr<core::ICommand> finalCmd;
    if (cmds.size() == 1U) {
        finalCmd = std::move(cmds.front());
    } else {
        finalCmd = std::make_unique<core::MacroCommand>("Match Color", std::move(cmds));
    }

    closeMatching();
    if (!projectController_.executeCommand(std::move(finalCmd))) {
        setStatus(projectController_.statusMessage(), true);
        return false;
    }

    setStatus(appliedClipCount == 1U
                  ? QStringLiteral("Matched color.")
                  : QStringLiteral("Matched color on %1 clips.").arg(appliedClipCount),
              false);
    return true;
}

} // namespace cutpro::app
