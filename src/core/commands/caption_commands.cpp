#include <cutpro/core/commands/caption_commands.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <variant>

namespace cutpro::core {

namespace {

void rebuildTrackCaptionCueCache(Track& track) {
    if (track.type != TrackType::Caption) {
        return;
    }
    std::stable_sort(track.clips.begin(),
                     track.clips.end(),
                     [](const Clip& a, const Clip& b) noexcept {
                         return a.timelineStart < b.timelineStart;
                     });
    track.captionCues.clear();
    track.captionCues.reserve(track.clips.size());
    for (const Clip& c : track.clips) {
        if (const auto* ts = std::get_if<TextClipSource>(&c.source)) {
            if (ts->captionData.has_value()) {
                track.captionCues.push_back(*ts->captionData);
            } else {
                CaptionSegment seg;
                seg.fullText = ts->text;
                seg.style = ts->style;
                seg.words = SubtitleIo::buildProportionalTimedWords(ts->text, c.duration);
                track.captionCues.push_back(std::move(seg));
            }
        }
    }
}

[[nodiscard]] std::string summarizeCueName(std::string_view utf8Text) {
    std::string flat;
    flat.reserve(std::min<std::size_t>(utf8Text.size(), 48U));
    for (const char ch : utf8Text) {
        if (ch == '\r' || ch == '\n') {
            if (!flat.empty() && flat.back() != ' ') {
                flat.push_back(' ');
            }
        } else {
            flat.push_back(ch);
        }
        if (flat.size() >= 48U) {
            break;
        }
    }
    return flat.empty() ? std::string("Caption") : flat;
}

} // namespace

std::vector<TimedCaptionCue> extractCaptionCuesFromSequence(const Sequence& sequence) {
    std::vector<TimedCaptionCue> out;
    for (const Track& track : sequence.tracks) {
        if (track.type != TrackType::Caption || !track.visible || track.muted) {
            continue;
        }
        for (const Clip& clip : track.clips) {
            if (!clip.enabled) {
                continue;
            }
            const auto* ts = std::get_if<TextClipSource>(&clip.source);
            if (ts == nullptr) {
                continue;
            }

            TimedCaptionCue cue;
            cue.startTime = clip.timelineStart;
            cue.duration = clip.duration;
            cue.text = ts->captionData.has_value() && !ts->captionData->fullText.empty()
                           ? ts->captionData->fullText
                           : ts->text;
            if (ts->captionData.has_value() && !ts->captionData->words.empty()) {
                cue.words = ts->captionData->words;
            } else {
                cue.words = SubtitleIo::buildProportionalTimedWords(cue.text, cue.duration);
            }
            out.push_back(std::move(cue));
        }
    }

    std::stable_sort(out.begin(),
                     out.end(),
                     [](const TimedCaptionCue& a, const TimedCaptionCue& b) noexcept {
                         return a.startTime < b.startTime;
                     });
    return out;
}

GenerateCaptionsCommand::GenerateCaptionsCommand(SequenceId sequenceId,
                                                 std::vector<TimedCaptionCue> cues,
                                                 CaptionStyle style,
                                                 bool replaceExistingCaptions,
                                                 Vec2 defaultNormalizedPos)
    : sequenceId_(std::move(sequenceId)),
      cues_(std::move(cues)),
      style_(std::move(style)),
      replaceExisting_(replaceExistingCaptions),
      defaultNormalizedPos_(defaultNormalizedPos) {}

Result<void> GenerateCaptionsCommand::execute(Project& project) {
    if (executedOnce_ && afterProject_.has_value()) {
        project = *afterProject_;
        return Result<void>::ok();
    }

    Project candidate = project;
    const auto seqIt = candidate.sequences.find(sequenceId_);
    if (seqIt == candidate.sequences.end()) {
        return Err(ErrorCode::NotFound,
                   "Sequence '" + sequenceId_.value() + "' not found for GenerateCaptionsCommand");
    }
    Sequence& seq = seqIt->second;

    // Locate existing unlocked `TrackType::Caption` track or insert one right above all visual tracks
    Track* captionTrack = nullptr;
    for (Track& t : seq.tracks) {
        if (t.type == TrackType::Caption) {
            if (t.locked) {
                return Err(ErrorCode::InvalidState,
                           "Caption track '" + t.id.value() + "' is locked");
            }
            captionTrack = &t;
            break;
        }
    }

    if (captionTrack == nullptr) {
        Track newTrack;
        newTrack.id = TrackId{"cc1"};
        std::size_t suffix = 2;
        while (std::any_of(seq.tracks.begin(), seq.tracks.end(), [&](const Track& t) {
            return t.id == newTrack.id;
        })) {
            newTrack.id = TrackId{"cc" + std::to_string(suffix++)};
        }
        newTrack.name = "CC1  •  Auto Captions";
        newTrack.type = TrackType::Caption;
        newTrack.visible = true;
        newTrack.syncLock = true;

        // Place right before the first Audio track so Captions composite on top of all Video tracks!
        auto insertIt = std::find_if(seq.tracks.begin(), seq.tracks.end(), [](const Track& t) {
            return t.type == TrackType::Audio;
        });
        auto placedIt = seq.tracks.insert(insertIt, std::move(newTrack));
        captionTrack = &(*placedIt);
    }

    affectedTrackId_ = captionTrack->id;

    if (replaceExisting_) {
        captionTrack->clips.clear();
        captionTrack->transitions.clear();
        captionTrack->captionCues.clear();
    }

    std::unordered_set<ClipId> usedClipIds;
    for (const Track& t : seq.tracks) {
        for (const Clip& c : t.clips) {
            usedClipIds.insert(c.id);
        }
    }

    std::vector<TimedCaptionCue> sortedCues = cues_;
    std::stable_sort(sortedCues.begin(),
                     sortedCues.end(),
                     [](const TimedCaptionCue& a, const TimedCaptionCue& b) noexcept {
                         return a.startTime < b.startTime;
                     });

    const Rational fps = seq.frameRate;
    const RationalTime oneFrame{1, fps};
    RationalTime minAllowedStart{0, fps};
    if (!replaceExisting_ && !captionTrack->clips.empty()) {
        minAllowedStart = captionTrack->clips.back().timelineRange().end();
    }

    std::size_t nextIdIdx = 1;
    for (const TimedCaptionCue& rawCue : sortedCues) {
        if (rawCue.text.empty()) {
            continue;
        }

        RationalTime startFrames = rawCue.startTime.rescaledTo(fps, RoundingMode::Nearest);
        if (startFrames < minAllowedStart) {
            startFrames = minAllowedStart;
        }

        RationalTime endFrames = rawCue.endTime().rescaledTo(fps, RoundingMode::Nearest);
        RationalTime durFrames = endFrames - startFrames;
        if (durFrames < oneFrame) {
            durFrames = oneFrame;
        }

        ClipId cid{"cap_cue_" + std::to_string(nextIdIdx++)};
        while (usedClipIds.contains(cid)) {
            cid = ClipId{"cap_cue_" + std::to_string(nextIdIdx++)};
        }
        usedClipIds.insert(cid);

        CaptionSegment seg;
        seg.fullText = rawCue.text;
        seg.style = style_;
        if (!rawCue.words.empty()) {
            seg.words.reserve(rawCue.words.size());
            for (TimedWord w : rawCue.words) {
                if (w.startOffset.isNegative()) {
                    w.startOffset = RationalTime{0, w.startOffset.rate()};
                }
                if (w.duration.value() <= 0) {
                    w.duration = RationalTime{1, Rational{1000, 1}};
                }
                seg.words.push_back(std::move(w));
            }
        } else {
            seg.words = SubtitleIo::buildProportionalTimedWords(rawCue.text, durFrames);
        }

        TextClipSource txtSrc;
        txtSrc.text = rawCue.text;
        txtSrc.style = style_;
        txtSrc.captionData = seg;

        Clip clip;
        clip.id = cid;
        clip.name = summarizeCueName(rawCue.text);
        clip.source = std::move(txtSrc);
        clip.timelineStart = startFrames;
        clip.duration = durFrames;
        clip.sourceIn = RationalTime{0, fps};
        clip.transform.position.setStaticValue(defaultNormalizedPos_);

        minAllowedStart = clip.timelineRange().end();
        captionTrack->clips.push_back(std::move(clip));
    }

    rebuildTrackCaptionCueCache(*captionTrack);

    beforeProject_ = project;
    afterProject_ = candidate;
    project = std::move(candidate);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> GenerateCaptionsCommand::undo(Project& project) {
    if (!beforeProject_.has_value()) {
        return Err(ErrorCode::InvalidState, "GenerateCaptionsCommand was not executed");
    }
    project = *beforeProject_;
    return Result<void>::ok();
}

std::string GenerateCaptionsCommand::description() const {
    return "Generate Captions (" + std::to_string(cues_.size()) + " cues)";
}

UpdateCaptionCueCommand::UpdateCaptionCueCommand(SequenceId sequenceId,
                                                 ClipId clipId,
                                                 std::optional<std::string> newText,
                                                 std::optional<RationalTime> newStartTime,
                                                 std::optional<RationalTime> newDuration,
                                                 std::string mergeKey)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      newText_(std::move(newText)),
      newStartTime_(newStartTime),
      newDuration_(newDuration),
      mergeKey_(std::move(mergeKey)) {}

Result<void> UpdateCaptionCueCommand::execute(Project& project) {
    if (afterProject_.has_value()) {
        project = *afterProject_;
        return Result<void>::ok();
    }

    Project candidate = project;
    const auto seqIt = candidate.sequences.find(sequenceId_);
    if (seqIt == candidate.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence not found for UpdateCaptionCueCommand");
    }
    Sequence& seq = seqIt->second;

    Track* targetTrack = nullptr;
    Clip* targetClip = nullptr;
    for (Track& t : seq.tracks) {
        for (Clip& c : t.clips) {
            if (c.id == clipId_) {
                targetTrack = &t;
                targetClip = &c;
                break;
            }
        }
        if (targetClip != nullptr) {
            break;
        }
    }

    if (targetClip == nullptr || targetTrack == nullptr) {
        return Err(ErrorCode::NotFound, "Caption clip '" + clipId_.value() + "' not found");
    }
    if (targetTrack->locked) {
        return Err(ErrorCode::InvalidState, "Caption track is locked");
    }

    auto* txtSrc = std::get_if<TextClipSource>(&targetClip->source);
    if (txtSrc == nullptr) {
        return Err(ErrorCode::InvalidArgument, "Target clip is not a TextClipSource caption");
    }

    const Rational fps = seq.frameRate;
    const RationalTime oneFrame{1, fps};
    const double oldDurSec = std::max(1e-4, targetClip->duration.toSecondsDouble());

    if (newStartTime_.has_value()) {
        RationalTime st = newStartTime_->rescaledTo(fps, RoundingMode::Nearest);
        if (st.isNegative()) {
            st = RationalTime{0, fps};
        }
        targetClip->timelineStart = st;
    }

    bool durationChanged = false;
    if (newDuration_.has_value()) {
        RationalTime dur = newDuration_->rescaledTo(fps, RoundingMode::Nearest);
        if (dur < oneFrame) {
            dur = oneFrame;
        }
        durationChanged = (dur != targetClip->duration);
        targetClip->duration = dur;
    }

    if (newText_.has_value()) {
        if (newText_->empty()) {
            return Err(ErrorCode::InvalidArgument, "Caption text cannot be empty");
        }
        const bool textActuallyChanged = (*newText_ != txtSrc->text);
        txtSrc->text = *newText_;
        targetClip->name = summarizeCueName(txtSrc->text);
        if (!txtSrc->captionData.has_value()) {
            CaptionSegment seg;
            seg.fullText = txtSrc->text;
            seg.style = txtSrc->style;
            seg.words = SubtitleIo::buildProportionalTimedWords(txtSrc->text, targetClip->duration);
            txtSrc->captionData = std::move(seg);
        } else {
            txtSrc->captionData->fullText = txtSrc->text;
            if (textActuallyChanged) {
                txtSrc->captionData->words =
                    SubtitleIo::buildProportionalTimedWords(txtSrc->text, targetClip->duration);
            }
        }
    } else if (durationChanged && txtSrc->captionData.has_value() &&
               !txtSrc->captionData->words.empty()) {
        // Scale existing word offsets proportionally when cue duration is stretched/trimmed
        const double scaleRatio = targetClip->duration.toSecondsDouble() / oldDurSec;
        const Rational scaleRat =
            Rational::fromDouble(std::max(0.01, scaleRatio), 1000000).valueOr(Rational{1, 1});
        for (TimedWord& w : txtSrc->captionData->words) {
            w.startOffset = w.startOffset.scaledBy(scaleRat, RoundingMode::Nearest)
                                .valueOr(w.startOffset);
            w.duration =
                w.duration.scaledBy(scaleRat, RoundingMode::Nearest).valueOr(w.duration);
        }
    }

    rebuildTrackCaptionCueCache(*targetTrack);

    beforeProject_ = project;
    afterProject_ = candidate;
    project = std::move(candidate);
    return Result<void>::ok();
}

Result<void> UpdateCaptionCueCommand::undo(Project& project) {
    if (!beforeProject_.has_value()) {
        return Err(ErrorCode::InvalidState, "UpdateCaptionCueCommand was not executed");
    }
    project = *beforeProject_;
    return Result<void>::ok();
}

std::string UpdateCaptionCueCommand::description() const {
    return "Edit Caption Cue";
}

bool UpdateCaptionCueCommand::tryMergeWith(const ICommand& next) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const UpdateCaptionCueCommand*>(&next);
    if (other == nullptr || other->mergeKey_ != mergeKey_ || other->clipId_ != clipId_ ||
        !other->afterProject_.has_value()) {
        return false;
    }
    afterProject_ = other->afterProject_;
    return true;
}

ApplyCaptionTrackStyleCommand::ApplyCaptionTrackStyleCommand(SequenceId sequenceId,
                                                             CaptionStyle style,
                                                             std::string mergeKey)
    : sequenceId_(std::move(sequenceId)),
      style_(std::move(style)),
      mergeKey_(std::move(mergeKey)) {}

Result<void> ApplyCaptionTrackStyleCommand::execute(Project& project) {
    if (afterProject_.has_value()) {
        project = *afterProject_;
        return Result<void>::ok();
    }

    Project candidate = project;
    const auto seqIt = candidate.sequences.find(sequenceId_);
    if (seqIt == candidate.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence not found for ApplyCaptionTrackStyleCommand");
    }

    for (Track& track : seqIt->second.tracks) {
        if (track.type != TrackType::Caption || track.locked) {
            continue;
        }
        for (Clip& clip : track.clips) {
            if (auto* ts = std::get_if<TextClipSource>(&clip.source)) {
                ts->style = style_;
                if (ts->captionData.has_value()) {
                    ts->captionData->style = style_;
                }
            }
        }
        rebuildTrackCaptionCueCache(track);
    }

    beforeProject_ = project;
    afterProject_ = candidate;
    project = std::move(candidate);
    return Result<void>::ok();
}

Result<void> ApplyCaptionTrackStyleCommand::undo(Project& project) {
    if (!beforeProject_.has_value()) {
        return Err(ErrorCode::InvalidState, "ApplyCaptionTrackStyleCommand was not executed");
    }
    project = *beforeProject_;
    return Result<void>::ok();
}

std::string ApplyCaptionTrackStyleCommand::description() const {
    return "Update Caption Style";
}

bool ApplyCaptionTrackStyleCommand::tryMergeWith(const ICommand& next) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const ApplyCaptionTrackStyleCommand*>(&next);
    if (other == nullptr || other->mergeKey_ != mergeKey_ || !other->afterProject_.has_value()) {
        return false;
    }
    afterProject_ = other->afterProject_;
    return true;
}

} // namespace cutpro::core
