#include <cutpro/audio/engine/audio_prefetch_worker.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <utility>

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

void AudioPrefetchWorker::playInstead(std::shared_ptr<const core::SequenceSnapshot> sequence) {
    const std::scoped_lock lock(insteadMutex_);
    instead_ = std::move(sequence);
}

void AudioPrefetchWorker::mixAtRate(const core::SequenceSnapshot& sequence, std::int64_t cursor, std::size_t frames,
                                    int rate, std::vector<float>& scratch) {
    const auto step = static_cast<std::size_t>(std::abs(rate));
    const std::size_t taken = frames * step;
    if (scratch.size() < taken * 2U) {
        scratch.resize(taken * 2U);
    }
    if (rate == 1) {
        mixer_.mixRange(sequence, cursor, frames, clock_.sampleRate(), scratch.data());
        return;
    }
    const std::int64_t from = rate > 0 ? cursor : cursor - static_cast<std::int64_t>(taken);
    const auto beforeStart = static_cast<std::size_t>(std::clamp<std::int64_t>(-from, 0, static_cast<std::int64_t>(taken)));
    std::fill_n(scratch.begin(), beforeStart * 2U, 0.0f);
    if (beforeStart < taken) {
        mixer_.mixRange(sequence, std::max<std::int64_t>(0, from), taken - beforeStart, clock_.sampleRate(),
                        scratch.data() + beforeStart * 2U);
    }
    if (rate < 0) {
        for (std::size_t a = 0, b = taken - 1U; a < b; ++a, --b) {
            std::swap(scratch[a * 2U], scratch[b * 2U]);
            std::swap(scratch[a * 2U + 1U], scratch[b * 2U + 1U]);
        }
    }
    if (step > 1U) {
        const float share = 1.0f / static_cast<float>(step);
        for (std::size_t i = 0; i < frames; ++i) {
            for (std::size_t channel = 0; channel < 2U; ++channel) {
                float sum = 0.0f;
                for (std::size_t k = 0; k < step; ++k) {
                    sum += scratch[(i * step + k) * 2U + channel];
                }
                scratch[i * 2U + channel] = sum * share;
            }
        }
    }
}

void AudioPrefetchWorker::workerLoop(std::stop_token stopToken) {
    const std::size_t chunkFrames = std::max<std::size_t>(64, options_.mixChunkFrames);
    const std::size_t targetCushion =
        std::min(std::max(chunkFrames, options_.targetCushionFrames), ringBuffer_.capacityFrames());

    const std::size_t reverseChunk =
        std::max(chunkFrames, std::min(options_.reverseChunkFrames, targetCushion / 2U)); // One is heard while the next is mixed
    std::vector<float> mixScratch(chunkFrames * 2U, 0.0f);
    int rate = clock_.rate();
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
            const int sampledRate = clock_.rate();
            if (clock_.seekGeneration() != curGen) {
                continue; // Concurrent seek occurred while reading sample cursor; retry
            }
            ringBuffer_.requestFlush();
            mixer_.resetAllMeters();
            nextSampleCursor = sampledPos;
            rate = sampledRate;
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
            toMix = std::min({rate < 0 ? reverseChunk : chunkFrames, targetCushion - logicalBuffered, physicalWritable});
            if (rate < 0 && toMix < reverseChunk) {
                toMix = 0; // Waits until there is room for a whole one
            }
        }

        bool wroteAny = false;
        if (toMix > 0) {
            // Safe to call `acquire()` on this background prefetch thread (NEVER in audio callback!)
            std::shared_ptr<const core::SequenceSnapshot> snap;
            {
                const std::scoped_lock lock(insteadMutex_);
                snap = instead_;
            }
            if (snap == nullptr) {
                snap = snapshotPublisher_.acquire();
            }
            if (snap != nullptr && std::abs(rate) <= options_.fastestHeard) {
                mixAtRate(*snap, nextSampleCursor, toMix, rate, mixScratch);
            } else {
                mixScratch.assign(std::max(mixScratch.size(), toMix * 2U), 0.0f);
            }

            // Re-verify seek generation did not change while mixing before pushing to ring buffer!
            if (clock_.seekGeneration() == localGen) {
                const std::size_t written = ringBuffer_.write(mixScratch.data(), toMix);
                if (written > 0) {
                    nextSampleCursor += static_cast<std::int64_t>(written) * rate;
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
