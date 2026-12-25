#include "controllers/source_controller.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace cutpro::app {

SourceController::SourceController(ProjectController& projectController,
                                   MediaBinModel& mediaBinModel,
                                   PlaybackController& playbackController,
                                   TimelineController& timelineController,
                                   QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel),
      playbackController_(playbackController),
      timelineController_(timelineController) {
    connect(&projectController_, &ProjectController::snapshotPublished, this, &SourceController::onProjectChanged);
    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        close();
        places_.clear();
    });
    connect(&mediaBinModel_, &QAbstractItemModel::dataChanged, this, [this] {
        if (isOpen()) {
            Q_EMIT waveformChanged();
        }
    });
}

// ---- What is shown ----------------------------------------------------------------------------

QString SourceController::assetId() const {
    return asset_ ? QString::fromStdString(asset_->id.value()) : QString();
}

QString SourceController::name() const {
    return asset_ ? QString::fromStdString(asset_->name) : QString();
}

bool SourceController::hasPicture() const noexcept {
    return asset_ && (asset_->video.has_value() || asset_->kind == core::MediaKind::Image);
}

bool SourceController::hasSound() const noexcept {
    return asset_ && asset_->audio.has_value();
}

double SourceController::lengthSeconds() const {
    return asset_ ? core::sourceLength(*asset_).toSecondsDouble() : 0.0;
}

QVariantList SourceController::waveform() const {
    return hasSound() ? mediaBinModel_.waveformPeaksForAsset(asset_->id.value()) : QVariantList();
}

double SourceController::fromSeconds() const {
    return asset_ ? core::markedRange(*asset_).start().toSecondsDouble() : 0.0;
}

double SourceController::toSeconds() const {
    return asset_ ? core::markedRange(*asset_).end().toSecondsDouble() : 0.0;
}

QString SourceController::markedText() const {
    if (!asset_) {
        return {};
    }
    const core::Rational fps = rate();
    const std::int64_t frames = core::markedRange(*asset_).duration().toFrameIndex(fps, core::RoundingMode::Nearest);
    const std::int64_t perSecond = std::max<std::int64_t>(1, std::llround(fps.toDouble()));
    const std::int64_t seconds = frames / perSecond;
    const auto two = [](std::int64_t n) { return QStringLiteral("%1").arg(n, 2, 10, QLatin1Char('0')); };
    return two(seconds / 3600) + QLatin1Char(':') + two(seconds / 60 % 60) + QLatin1Char(':') + two(seconds % 60) +
           QLatin1Char(':') + two(frames % perSecond);
}

core::Rational SourceController::rate() const {
    const core::Sequence* seq = projectController_.activeSequence();
    const core::Rational timeline = seq != nullptr ? seq->frameRate : core::kRate30;
    return asset_ ? core::sourceRate(*asset_, timeline) : timeline;
}

std::int64_t SourceController::shownFrame() const {
    return playbackController_.sourceTime().toFrameIndex(rate(), core::RoundingMode::Floor);
}

std::shared_ptr<const core::SequenceSnapshot> SourceController::makeSequence() const {
    if (!asset_) {
        return nullptr;
    }
    auto made = core::SequenceSnapshot::create(core::makeSourceMonitor(*asset_, rate()), core::sourceMonitorSequenceId(), 1);
    return made ? std::move(made.value()) : nullptr;
}

// ---- Opening ----------------------------------------------------------------------------------

void SourceController::remember() {
    if (asset_) {
        places_[asset_->id] = playbackController_.sourceTime();
    }
}

bool SourceController::open(const QString& assetId) {
    const auto& assets = projectController_.project().assets;
    const auto it = assets.find(core::AssetId{assetId.toStdString()});
    if (it == assets.end()) {
        return false;
    }
    const core::MediaAsset& asset = it->second;
    if (!asset.video.has_value() && !asset.audio.has_value() && asset.kind != core::MediaKind::Image) {
        return false;
    }
    if (asset_ && asset_->id == asset.id) {
        playbackController_.setSourceActive(true);
        return true;
    }
    remember();
    asset_ = asset;
    const auto sequence = makeSequence();
    if (sequence == nullptr) {
        close();
        return false;
    }
    const auto place = places_.find(asset.id);
    playbackController_.openSource(sequence, place != places_.end() ? place->second : core::markedRange(asset).start());
    Q_EMIT sourceChanged();
    Q_EMIT marksChanged();
    Q_EMIT waveformChanged();
    return true;
}

bool SourceController::openSelected() {
    return open(mediaBinModel_.selectedAssetId());
}

void SourceController::close() {
    remember();
    playbackController_.closeSource();
    if (asset_) {
        asset_.reset();
        Q_EMIT sourceChanged();
        Q_EMIT marksChanged();
        Q_EMIT waveformChanged();
    }
}

void SourceController::switchSide() {
    if (isOpen()) {
        playbackController_.setSourceActive(!playbackController_.sourceActive());
    } else {
        (void)openSelected();
    }
}

void SourceController::onProjectChanged() {
    if (!asset_) {
        return;
    }
    const auto& assets = projectController_.project().assets;
    const auto it = assets.find(asset_->id);
    if (it == assets.end()) { // Its import was undone
        close();
        return;
    }
    if (it->second == *asset_) {
        return;
    }
    core::MediaAsset sameMarks = it->second;
    sameMarks.markIn = asset_->markIn;
    sameMarks.markOut = asset_->markOut;
    const bool onlyMarks = sameMarks == *asset_;
    asset_ = it->second;
    if (!onlyMarks) {
        playbackController_.updateSource(makeSequence());
        Q_EMIT sourceChanged();
    }
    Q_EMIT marksChanged();
}

// ---- Marks ------------------------------------------------------------------------------------

void SourceController::seek(double seconds) {
    if (isOpen()) {
        const core::Rational fps = rate();
        playbackController_.seekSource(core::RationalTime::fromFrames(
            std::max<std::int64_t>(0, static_cast<std::int64_t>(std::floor(seconds * fps.toDouble() + 1e-6))), fps));
    }
}

void SourceController::setMarks(std::optional<core::RationalTime> in, std::optional<core::RationalTime> out) {
    if (asset_ && (in != asset_->markIn || out != asset_->markOut)) {
        projectController_.executeCommand(
            std::make_unique<core::SetSourceMarksCommand>(asset_->id, std::move(in), std::move(out)));
    }
}

void SourceController::markIn() {
    if (asset_) {
        setMarks(core::RationalTime::fromFrames(shownFrame(), rate()), asset_->markOut);
    }
}

void SourceController::markOut() {
    if (asset_) {
        const core::RationalTime behind = core::RationalTime::fromFrames(shownFrame() + 1, rate());
        setMarks(asset_->markIn, std::min(behind, core::sourceLength(*asset_)));
    }
}

void SourceController::clearMarks() {
    setMarks(std::nullopt, std::nullopt);
}

void SourceController::goToIn() {
    if (asset_) {
        playbackController_.seekSource(core::markedRange(*asset_).start());
    }
}

void SourceController::goToOut() {
    if (asset_) {
        // The last frame that is used
        const core::Rational fps = rate();
        const std::int64_t end = core::markedRange(*asset_).end().toFrameIndex(fps, core::RoundingMode::Ceil);
        playbackController_.seekSource(core::RationalTime::fromFrames(std::max<std::int64_t>(0, end - 1), fps));
    }
}

// ---- Onto the timeline ------------------------------------------------------------------------

core::AssetId SourceController::wanted() const {
    return asset_ ? asset_->id : core::AssetId{mediaBinModel_.selectedAssetId().toStdString()};
}

bool SourceController::place(const core::AssetId& id, core::SourceEditMode mode) {
    if (id.empty()) {
        projectController_.setStatusMessage(QStringLiteral("Select a file in the media panel first"));
        return false;
    }
    const auto end = timelineController_.placeSourceAt(id, mode, playbackController_.currentTime());
    if (!end.has_value()) {
        return false;
    }
    playbackController_.movePlayhead(*end);
    return true;
}

bool SourceController::insert() {
    return place(wanted(), core::SourceEditMode::Insert);
}

bool SourceController::overwrite() {
    return place(wanted(), core::SourceEditMode::Overwrite);
}

bool SourceController::insertFile(const QString& assetId) {
    return place(core::AssetId{assetId.toStdString()}, core::SourceEditMode::Insert);
}

} // namespace cutpro::app
