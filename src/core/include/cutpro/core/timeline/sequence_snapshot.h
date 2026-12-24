#pragma once

#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/time_range.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cutpro::core {

class TrackSnapshot {
public:
    explicit TrackSnapshot(Track track);

    [[nodiscard]] const TrackId& id() const noexcept { return track_.id; }
    [[nodiscard]] const std::string& name() const noexcept { return track_.name; }
    [[nodiscard]] TrackType type() const noexcept { return track_.type; }
    [[nodiscard]] bool muted() const noexcept { return track_.muted; }
    [[nodiscard]] bool solo() const noexcept { return track_.solo; }
    [[nodiscard]] bool locked() const noexcept { return track_.locked; }
    [[nodiscard]] bool syncLock() const noexcept { return track_.syncLock; }
    [[nodiscard]] bool magnetic() const noexcept { return track_.magnetic; }
    [[nodiscard]] bool visible() const noexcept { return track_.visible; }
    [[nodiscard]] BlendMode blendMode() const noexcept { return track_.blendMode; }
    [[nodiscard]] const AnimatableProperty<float>& opacity() const noexcept {
        return track_.opacity;
    }
    [[nodiscard]] const AudioChannelStrip& channelStrip() const noexcept {
        return track_.channelStrip;
    }
    [[nodiscard]] const std::vector<Clip>& clips() const noexcept { return track_.clips; }
    [[nodiscard]] const std::vector<Transition>& transitions() const noexcept {
        return track_.transitions;
    }
    [[nodiscard]] const std::vector<CaptionSegment>& captionCues() const noexcept {
        return track_.captionCues;
    }

    // O(log N) lookup of the clip active at `timelineTime` (or nullptr if in a gap).
    [[nodiscard]] const Clip* clipAt(const RationalTime& timelineTime) const noexcept;

    // O(log N + K) lookup of all clips overlapping half-open `range`.
    [[nodiscard]] std::vector<const Clip*> activeClipsInRange(const TimeRange& range) const;

private:
    Track track_;
};

class SequenceSnapshot {
public:
    struct ActiveClipRef {
        const TrackSnapshot* track = nullptr;
        std::size_t trackIndex = 0;
        const Clip* clip = nullptr;
    };

    [[nodiscard]] static Result<std::shared_ptr<const SequenceSnapshot>> create(
        const Project& project,
        const SequenceId& sequenceId,
        std::uint64_t version);

    [[nodiscard]] std::uint64_t version() const noexcept { return version_; }
    [[nodiscard]] const SequenceId& id() const noexcept { return id_; }
    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    [[nodiscard]] Rational frameRate() const noexcept { return frameRate_; }
    [[nodiscard]] std::uint32_t width() const noexcept { return width_; }
    [[nodiscard]] std::uint32_t height() const noexcept { return height_; }
    [[nodiscard]] const std::string& aspectLabel() const noexcept { return aspectLabel_; }
    [[nodiscard]] CanvasFitMode defaultScalingMode() const noexcept { return defaultScalingMode_; }
    [[nodiscard]] const CanvasBackgroundSettings& background() const noexcept {
        return background_;
    }
    [[nodiscard]] const std::optional<RationalTime>& coverFrameTimestamp() const noexcept {
        return coverFrameTimestamp_;
    }
    [[nodiscard]] std::uint32_t sampleRate() const noexcept { return sampleRate_; }
    [[nodiscard]] const ColorSpace& colorSpace() const noexcept { return colorSpace_; }
    [[nodiscard]] const AudioChannelStrip& masterBus() const noexcept { return masterBus_; }
    [[nodiscard]] RationalTime totalDuration() const noexcept { return totalDuration_; }

    [[nodiscard]] const std::vector<TrackSnapshot>& tracks() const noexcept { return tracks_; }

    [[nodiscard]] std::vector<ActiveClipRef> clipsAt(const RationalTime& timelineTime) const;
    [[nodiscard]] std::vector<ActiveClipRef> activeClipsInRange(const TimeRange& range) const;
    [[nodiscard]] std::optional<ActiveClipRef> findClip(const ClipId& clipId) const noexcept;

    [[nodiscard]] const MediaAsset* findAsset(const AssetId& assetId) const noexcept;
    [[nodiscard]] std::shared_ptr<const SequenceSnapshot> findNestedSequence(
        const SequenceId& nestedId) const noexcept;
    [[nodiscard]] const TemplateManifest& templateManifest() const noexcept {
        return *templateManifest_;
    }
    [[nodiscard]] const PlaceholderSlot* findUnfilledSlotForClip(
        const ClipId& clipId) const noexcept;

private:
    SequenceSnapshot() = default;

    [[nodiscard]] static Result<std::shared_ptr<const SequenceSnapshot>> buildRecursive(
        const Project& project,
        const SequenceId& sequenceId,
        std::uint64_t version,
        const std::shared_ptr<const AssetLibrary>& sharedAssets,
        const std::shared_ptr<const TemplateManifest>& sharedManifest,
        std::unordered_map<SequenceId, std::shared_ptr<const SequenceSnapshot>>& builtCache);

    std::uint64_t version_ = 0;
    SequenceId id_;
    std::string name_;
    Rational frameRate_ = kRate30;
    std::uint32_t width_ = 1920;
    std::uint32_t height_ = 1080;
    std::string aspectLabel_ = "16:9";
    CanvasFitMode defaultScalingMode_ = CanvasFitMode::Fit;
    CanvasBackgroundSettings background_{};
    std::optional<RationalTime> coverFrameTimestamp_{};
    std::uint32_t sampleRate_ = 48000;
    ColorSpace colorSpace_ = ColorSpace::bt709Limited();
    AudioChannelStrip masterBus_;
    RationalTime totalDuration_{0, kRate30};

    std::vector<TrackSnapshot> tracks_;
    std::unordered_map<ClipId, std::pair<std::size_t, std::size_t>> clipIndexById_;
    std::shared_ptr<const AssetLibrary> assets_;
    std::shared_ptr<const TemplateManifest> templateManifest_ =
        std::make_shared<const TemplateManifest>();
    std::unordered_map<SequenceId, std::shared_ptr<const SequenceSnapshot>> nestedSequences_;
};

// Publishes immutable `SequenceSnapshot` instances from the UI/command thread to background
// render, video decode, export, and audio-prefetch workers without blocking edits.
//
// REAL-TIME AUDIO THREAD WARNING (`AGENTS.md` Rule 2):
// On MSVC STL, `std::atomic<std::shared_ptr<T>>` uses an internal spinlock (`is_lock_free() == false`)
// rather than wait-free hardware atomics. Therefore, `acquire()` MUST ONLY be called from UI,
// render, decode, export, or background audio-prefetch threads — NEVER inside the real-time
// `miniaudio` WASAPI callback!
class SequenceSnapshotPublisher {
public:
    SequenceSnapshotPublisher() = default;

    [[nodiscard]] Result<std::shared_ptr<const SequenceSnapshot>> publish(
        const Project& project,
        const SequenceId& sequenceId);

    [[nodiscard]] std::shared_ptr<const SequenceSnapshot> acquire() const noexcept {
        return current_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t latestPublishedVersion() const noexcept {
        const auto snap = acquire();
        return snap != nullptr ? snap->version() : 0ULL;
    }

    [[nodiscard]] static bool isAtomicSharedPtrLockFree() noexcept {
        const std::atomic<std::shared_ptr<const SequenceSnapshot>> probe{nullptr};
        return probe.is_lock_free();
    }

private:
    std::atomic<std::shared_ptr<const SequenceSnapshot>> current_{nullptr};
    std::atomic<std::uint64_t> nextVersion_{1};
};

} // namespace cutpro::core
