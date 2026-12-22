#include <cutpro/audio/engine/audio_prefetch_worker.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <vector>

namespace cutpro::audio {

AudioPrefetchWorker::AudioPrefetchWorker(
    const core::SequenceSnapshotPublisher& snapshotPublisher,
    MasterAudioClock& clock,
    LockFreePcmRingBuffer& ringBuffer,
    AudioPrefetchOptions options,
    AudioMediaPathResolver pathResolver)
    : snapshotPublisher_(snapshotPublisher),
      clock_(clock),
      ringBuffer_(ringBuffer),
      options_(options),
      mixer_(12, std::move(pathResolver)),
      workerThread_([this](std::stop_token st) { workerLoop(std::move(st)); }) {}

AudioPrefetchWorker::~AudioPrefetchWorker() {
    workerThread_.request_stop();
    notifyWake();
}

void AudioPrefetchWorker::notifyWake() noexcept {
    wakeCv_.notify_all();
}

void AudioPrefetchWorker::workerLoop(std::stop_token stopToken) {
    const std::size_t chunkFrames = std::max<std::size_t>(64, options_.mixChunkFrames);
    const std::size_t targetCushion =
        std::min(std::max(chunkFrames, options_.targetCushionFrames), ringBuffer_.capacityFrames());

    std::vector<float> mixScratch(chunkFrames * 2U, 0.0f);
    std::uint64_t localGen = 0;
    std::int64_t nextSampleCursor = clock_.currentSample();

    while (!stopToken.stop_requested()) {
        std::uint64_t curGen = clock_.seekGeneration();
        if ((curGen & 1ULL) == 0ULL) {
            // Seek update is mid-flight on another thread; yield briefly until settled (odd gen)
            std::this_thread::yield();
            continue;
        }
        if (curGen != localGen) {
            const std::int64_t sampledPos = clock_.currentSample();
            if (clock_.seekGeneration() != curGen) {
                continue; // Concurrent seek occurred while reading sample cursor; retry
            }
            ringBuffer_.requestFlush();
            nextSampleCursor = sampledPos;
            localGen = curGen;
            observedSeekGen_.store(localGen, std::memory_order_release);
            flushCount_.fetch_add(1, std::memory_order_acq_rel);
        }

        const std::size_t logicalBuffered = ringBuffer_.availableToRead();
        const std::size_t physicalWritable = ringBuffer_.availableToWrite();
        // Remember: `ringBuffer_.write` also guards physical unread `[rRaw, w)`.
        // Compute a chunk size that keeps logical cushion <= targetCushion.
        std::size_t toMix = 0;
        if (logicalBuffered < targetCushion && physicalWritable > 0) {
            toMix = std::min({chunkFrames, targetCushion - logicalBuffered, physicalWritable});
        }

        bool wroteAny = false;
        if (toMix > 0) {
            // Safe to call `acquire()` on this background prefetch thread (NEVER in audio callback!)
            const auto snap = snapshotPublisher_.acquire();
            if (snap != nullptr) {
                mixer_.mixRange(
                    *snap, nextSampleCursor, toMix, clock_.sampleRate(), mixScratch.data());
            } else {
                std::memset(mixScratch.data(), 0, toMix * 2U * sizeof(float));
            }

            // Re-verify seek generation did not change while mixing before pushing to ring buffer!
            if (clock_.seekGeneration() == localGen) {
                const std::size_t written = ringBuffer_.write(mixScratch.data(), toMix);
                if (written > 0) {
                    nextSampleCursor += static_cast<std::int64_t>(written);
                    mixedFramesCount_.fetch_add(written, std::memory_order_relaxed);
                    wroteAny = true;
                }
            } else {
                continue; // Loop immediately to handle the new seek generation
            }
        }

        if (!wroteAny) {
            std::unique_lock lock(wakeMutex_);
            wakeCv_.wait_for(lock, std::chrono::milliseconds(4), [&]() {
                return stopToken.stop_requested() || clock_.seekGeneration() != localGen;
            });
        }
    }
}

} // namespace cutpro::audio
