#pragma once

#include <cutpro/audio/engine/lock_free_pcm_ring_buffer.h>
#include <cutpro/audio/engine/master_audio_clock.h>
#include <cutpro/audio/mixer/multi_track_mixer.h>
#include <cutpro/core/timeline/sequence_snapshot.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

namespace cutpro::audio {

struct AudioPrefetchOptions {
    std::size_t targetCushionFrames = 16000; // ~333 ms at 48 kHz
    std::size_t mixChunkFrames = 1024;       // ~21.3 ms per mix quantum
    std::size_t reverseChunkFrames = 8192;   // Backwards every chunk is a seek, so there are fewer
    int fastestHeard = 2;                    // Silent at higher clock rates: not to be understood anyway
};

// Dedicated off-UI, off-callback background audio prefetch worker (`std::jthread`).
// - Calls `SequenceSnapshotPublisher::acquire()` ONLY on this worker thread (never in the
//   real-time audio callback, respecting MSVC's non-lock-free `atomic<shared_ptr>`).
// - Watches `MasterAudioClock::seekGeneration()` to flush stale samples on seek/scrub.
// - Keeps `LockFreePcmRingBuffer` topped up to `targetCushionFrames`.
class AudioPrefetchWorker {
public:
    AudioPrefetchWorker(const core::SequenceSnapshotPublisher& snapshotPublisher,
                        MasterAudioClock& clock,
                        LockFreePcmRingBuffer& ringBuffer,
                        AudioPrefetchOptions options = {},
                        AudioMediaPathResolver pathResolver = {});
    ~AudioPrefetchWorker();

    AudioPrefetchWorker(const AudioPrefetchWorker&) = delete;
    AudioPrefetchWorker& operator=(const AudioPrefetchWorker&) = delete;

    // Wakes the prefetch thread immediately after a seek, play, or timeline snapshot publish.
    void notifyWake() noexcept;

    // Plays this instead of the timeline, for the source monitor. Null goes back to the timeline.
    // Follow it with a seek, which drops what was mixed ahead.
    void playInstead(std::shared_ptr<const core::SequenceSnapshot> sequence);

    [[nodiscard]] std::uint64_t flushCount() const noexcept {
        return flushCount_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t mixedFramesCount() const noexcept {
        return mixedFramesCount_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t observedSeekGeneration() const noexcept {
        return observedSeekGen_.load(std::memory_order_acquire);
    }

    // Lock-free meter readouts forwarded directly from `MultiTrackMixer`.
    [[nodiscard]] BusMeterSnapshot readMasterMeter() const noexcept {
        return mixer_.readMasterMeter();
    }
    [[nodiscard]] BusMeterSnapshot readTrackMeter(std::string_view trackId) const noexcept {
        return mixer_.readTrackMeter(trackId);
    }
    void resetClipAndHoldIndicators() noexcept { mixer_.resetClipAndHoldIndicators(); }

private:
    void workerLoop(std::stop_token stopToken);
    // Mixes `frames` of output that start at `cursor` and run at `rate` into the front of `scratch`
    void mixAtRate(const core::SequenceSnapshot& sequence, std::int64_t cursor, std::size_t frames, int rate,
                   std::vector<float>& scratch);

    const core::SequenceSnapshotPublisher& snapshotPublisher_;
    MasterAudioClock& clock_;
    LockFreePcmRingBuffer& ringBuffer_;
    AudioPrefetchOptions options_;
    MultiTrackMixer mixer_;

    std::mutex insteadMutex_;
    std::shared_ptr<const core::SequenceSnapshot> instead_;

    std::mutex wakeMutex_;
    std::condition_variable wakeCv_;

    std::atomic<std::uint64_t> flushCount_{0};
    std::atomic<std::uint64_t> mixedFramesCount_{0};
    std::atomic<std::uint64_t> observedSeekGen_{0};

    std::jthread workerThread_;
};

} // namespace cutpro::audio
