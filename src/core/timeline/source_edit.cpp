#include <cutpro/core/timeline/source_edit.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace cutpro::core {

namespace {

constexpr std::uint32_t kLongestSide = 1920;
constexpr double kHighestRate = 240.0;

[[nodiscard]] bool isStill(const MediaAsset& asset) noexcept {
    return asset.kind == MediaKind::Image || asset.kind == MediaKind::Sticker || asset.duration.value() <= 0;
}

[[nodiscard]] Track& onlyTrack(Sequence& seq, const char* id, const char* name, TrackType type) {
    Track t;
    t.id = TrackId{id};
    t.name = name;
    t.type = type;
    seq.tracks.push_back(std::move(t));
    return seq.tracks.back();
}

} // namespace

RationalTime sourceLength(const MediaAsset& asset) {
    return isStill(asset) ? RationalTime{150, kRate30} : asset.duration;
}

Rational sourceRate(const MediaAsset& asset, const Rational& otherwise) {
    if (asset.video.has_value() && !isStill(asset)) {
        const Rational fps = asset.video->nominalFps;
        if (fps.num > 0 && fps.den > 0 && fps.toDouble() >= 1.0 && fps.toDouble() <= kHighestRate) {
            return fps;
        }
    }
    return otherwise;
}

TimeRange markedRange(const MediaAsset& asset) {
    const RationalTime length = sourceLength(asset);
    const RationalTime zero{0, length.rate()};
    const RationalTime from = std::clamp(asset.markIn.value_or(zero), zero, length);
    const RationalTime to = std::clamp(asset.markOut.value_or(length), zero, length);
    if (from >= to) { // The file became shorter than its marks
        return TimeRange{zero, length};
    }
    return TimeRange{from, to - from};
}

// ---- SetSourceMarksCommand ----

SetSourceMarksCommand::SetSourceMarksCommand(AssetId assetId, std::optional<RationalTime> in, std::optional<RationalTime> out)
    : assetId_(std::move(assetId)), in_(std::move(in)), out_(std::move(out)) {}

Result<void> SetSourceMarksCommand::execute(Project& project) {
    const auto it = project.assets.find(assetId_);
    if (it == project.assets.end()) {
        return Err(ErrorCode::NotFound, "The file is not in the project anymore");
    }
    MediaAsset& asset = it->second;
    const RationalTime length = sourceLength(asset);
    for (const auto& mark : {in_, out_}) {
        if (mark.has_value() && (!mark->isValid() || mark->isNegative() || *mark > length)) {
            return Err(ErrorCode::InvalidArgument, "A mark must be inside the file");
        }
    }
    inBefore_ = asset.markIn;
    outBefore_ = asset.markOut;
    if (in_.has_value() && out_.has_value() && *in_ >= *out_) {
        // The mark that was set last wins
        if (in_ != inBefore_) {
            out_.reset();
        } else {
            in_.reset();
        }
    }
    if ((in_.has_value() && *in_ >= length) || (out_.has_value() && out_->value() == 0)) {
        return Err(ErrorCode::InvalidArgument, "Nothing would be left between the marks");
    }
    asset.markIn = in_;
    asset.markOut = out_;
    return Result<void>::ok();
}

Result<void> SetSourceMarksCommand::undo(Project& project) {
    const auto it = project.assets.find(assetId_);
    if (it == project.assets.end()) {
        return Err(ErrorCode::NotFound, "The file is not in the project anymore");
    }
    it->second.markIn = inBefore_;
    it->second.markOut = outBefore_;
    return Result<void>::ok();
}

// ---- PlaceSourceCommand ----

PlaceSourceCommand::PlaceSourceCommand(SequenceId sequenceId, SourceEditMode mode, std::vector<SourcePlacement> placements)
    : sequenceId_(std::move(sequenceId)), mode_(mode), placements_(std::move(placements)) {}

Result<void> PlaceSourceCommand::execute(Project& project) {
    const auto it = project.sequences.find(sequenceId_);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    std::vector<Track>& tracks = it->second.tracks;
    if (executedOnce_) {
        for (const ChangedTrack& c : changed_) {
            if (c.index >= tracks.size()) {
                return Err(ErrorCode::InvalidState, "Track index out of bounds during redo");
            }
            tracks[c.index] = c.after;
        }
        return Result<void>::ok();
    }
    const std::vector<Track> before = tracks;
    if (const auto placed = placeSource(project, sequenceId_, mode_, placements_); !placed) {
        return placed;
    }
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        if (tracks[i] != before[i]) {
            changed_.push_back({i, before[i], tracks[i]});
        }
    }
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> PlaceSourceCommand::undo(Project& project) {
    const auto it = project.sequences.find(sequenceId_);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' missing during undo");
    }
    for (const ChangedTrack& c : changed_) {
        if (c.index >= it->second.tracks.size()) {
            return Err(ErrorCode::InvalidState, "Track index out of bounds during undo");
        }
        it->second.tracks[c.index] = c.before;
    }
    return Result<void>::ok();
}

std::string PlaceSourceCommand::description() const {
    const std::string name = placements_.empty() ? std::string() : placements_.front().clip.name;
    return (mode_ == SourceEditMode::Insert ? "Insert: " : "Overwrite: ") + name;
}

// ---- Source monitor ----

const SequenceId& sourceMonitorSequenceId() {
    static const SequenceId id{"source_monitor"};
    return id;
}

Project makeSourceMonitor(const MediaAsset& asset, const Rational& otherwise) {
    Project out;
    Sequence seq;
    seq.id = sourceMonitorSequenceId();
    seq.name = asset.name;
    seq.frameRate = sourceRate(asset, otherwise);
    if (asset.video.has_value() && asset.video->width > 0 && asset.video->height > 0) {
        double w = asset.video->width;
        double h = asset.video->height;
        if (std::abs(asset.video->rotationDegrees) % 180 == 90) {
            std::swap(w, h);
        }
        const double size = std::min(1.0, static_cast<double>(kLongestSide) / std::max(w, h));
        const auto even = [&](double side) {
            return std::max(2U, static_cast<std::uint32_t>(std::lround(side * size / 2.0)) * 2U);
        };
        seq.width = even(w);
        seq.height = even(h);
    }

    Clip clip;
    clip.name = asset.name;
    clip.source = MediaClipSource{asset.id};
    clip.timelineStart = RationalTime{0, seq.frameRate};
    clip.sourceIn = RationalTime{0, seq.frameRate};
    clip.duration = sourceLength(asset).rescaledTo(seq.frameRate, RoundingMode::Nearest);
    if (clip.duration.value() < 1) {
        clip.duration = RationalTime{1, seq.frameRate};
    }
    const bool hasPicture = asset.video.has_value() || asset.kind == MediaKind::Image;
    if (hasPicture) {
        clip.id = ClipId{"source_v_" + asset.id.value()};
        onlyTrack(seq, "source_v", "V", TrackType::Video).clips.push_back(clip);
    }
    if (asset.audio.has_value()) {
        // Linked, or the picture clip would play the same sound once more
        clip.id = ClipId{"source_a_" + asset.id.value()};
        if (hasPicture) {
            clip.linkGroupId = LinkGroupId{"source"};
            seq.tracks.back().clips.back().linkGroupId = clip.linkGroupId;
        }
        onlyTrack(seq, "source_a", "A", TrackType::Audio).clips.push_back(clip);
    }
    out.assets.emplace(asset.id, asset);
    out.activeSequenceId = seq.id;
    out.sequences.emplace(seq.id, std::move(seq));
    return out;
}

} // namespace cutpro::core
