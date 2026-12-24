#include <cutpro/core/commands/image_commands.h>

#include <algorithm>
#include <utility>

namespace cutpro::core {

namespace {

[[nodiscard]] Clip* findClip(Project& project, const SequenceId& sequenceId, const ClipId& clipId) {
    const auto seq = project.sequences.find(sequenceId);
    if (seq == project.sequences.end()) {
        return nullptr;
    }
    for (Track& t : seq->second.tracks) {
        for (Clip& c : t.clips) {
            if (c.id == clipId) return &c;
        }
    }
    return nullptr;
}

} // namespace

bool isAssetInUse(const Project& project, const AssetId& id) {
    for (const auto& [sequenceId, seq] : project.sequences) {
        for (const Track& t : seq.tracks) {
            for (const Clip& c : t.clips) {
                const auto* media = std::get_if<MediaClipSource>(&c.source);
                if (media != nullptr && media->assetId == id) return true;
            }
        }
    }
    return std::any_of(project.assets.begin(), project.assets.end(),
                       [&id](const auto& a) { return a.second.imageEdit.has_value() && a.second.imageEdit->sourceAssetId == id; });
}

SetClipPictureCommand::SetClipPictureCommand(SequenceId sequenceId, ClipId clipId, MediaAsset picture, std::string mergeKey, std::string description)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      picture_(std::move(picture)),
      mergeKey_(std::move(mergeKey)),
      description_(std::move(description)) {}

Result<void> SetClipPictureCommand::execute(Project& project) {
    Clip* clip = findClip(project, sequenceId_, clipId_);
    auto* media = clip != nullptr ? std::get_if<MediaClipSource>(&clip->source) : nullptr;
    if (media == nullptr) {
        return Err(ErrorCode::NotFound, "The picture is not on the timeline any more");
    }
    const AssetId old = media->assetId;
    before_ = *clip;
    dropped_.clear();
    added_.reset();
    if (project.assets.emplace(picture_.id, picture_).second) {
        added_ = picture_.id;
    }
    media->assetId = picture_.id;
    const auto previous = project.assets.find(old);
    if (previous != project.assets.end() && previous->second.imageEdit.has_value() && !isAssetInUse(project, old)) {
        dropped_.push_back(previous->second);
        project.assets.erase(previous);
    }
    return Result<void>::ok();
}

Result<void> SetClipPictureCommand::undo(Project& project) {
    Clip* clip = findClip(project, sequenceId_, clipId_);
    if (clip == nullptr || !before_.has_value()) {
        return Err(ErrorCode::InvalidState, "The picture change was never made");
    }
    *clip = *before_;
    if (added_.has_value()) {
        project.assets.erase(*added_);
    }
    for (const MediaAsset& a : dropped_) {
        project.assets.emplace(a.id, a);
    }
    return Result<void>::ok();
}

bool SetClipPictureCommand::tryMergeWith(const ICommand& incoming) {
    const auto* other = dynamic_cast<const SetClipPictureCommand*>(&incoming);
    if (other == nullptr || mergeKey_.empty() || other->mergeKey_ != mergeKey_ || other->sequenceId_ != sequenceId_ || other->clipId_ != clipId_) {
        return false;
    }
    // Versions in between never existed as far as undo is concerned
    for (const MediaAsset& a : other->dropped_) {
        if (added_.has_value() && a.id == *added_) {
            added_.reset();
        } else {
            dropped_.push_back(a);
        }
    }
    picture_ = other->picture_;
    if (other->added_.has_value()) {
        const auto same = std::find_if(dropped_.begin(), dropped_.end(), [&](const MediaAsset& a) { return a.id == *other->added_; });
        if (same != dropped_.end()) {
            dropped_.erase(same); // Back to a version from before
        } else {
            added_ = other->added_;
        }
    }
    return true;
}

} // namespace cutpro::core
