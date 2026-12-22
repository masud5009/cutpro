#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace cutpro::audio {

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324) // structure padded due to cache-line alignment specifier
#endif

// Pre-allocated, wait-free Single-Producer Single-Consumer (SPSC) interleaved float32 PCM ring buffer.
// - Producer (`AudioPrefetchWorker`): calls `write()` and `requestFlush()`.
// - Consumer (`miniaudio` real-time callback): calls `read()`.
// - Strictly zero heap allocations, zero mutex locks, and zero system calls after construction.
class LockFreePcmRingBuffer {
public:
    explicit LockFreePcmRingBuffer(std::size_t capacityFrames = 24000,
                                   std::uint32_t channels = 2);

    LockFreePcmRingBuffer(const LockFreePcmRingBuffer&) = delete;
    LockFreePcmRingBuffer& operator=(const LockFreePcmRingBuffer&) = delete;

    [[nodiscard]] std::size_t capacityFrames() const noexcept { return capacityFrames_; }
    [[nodiscard]] std::uint32_t channels() const noexcept { return channels_; }

    // Producer-side: writes up to `frameCount` interleaved frames; returns actual frames written.
    std::size_t write(const float* interleavedSrc, std::size_t frameCount) noexcept;

    // Consumer-side: reads up to `maxFrames` interleaved frames; returns actual frames read.
    std::size_t read(float* interleavedDst, std::size_t maxFrames) noexcept;

    // Producer-side wait-free flush signal: marks all currently queued frames as discarded so the
    // consumer skips past them on its next `read()` without producer/consumer write contention.
    void requestFlush() noexcept;

    // Single-threaded reset (for offline use / stopped device).
    void clear() noexcept;

    [[nodiscard]] std::size_t availableToRead() const noexcept;
    [[nodiscard]] std::size_t availableToWrite() const noexcept;

private:
    std::size_t capacityFrames_ = 0;
    std::uint32_t channels_ = 2;
    std::vector<float> storage_;

    alignas(64) std::atomic<std::uint64_t> writePosFrames_{0};
    std::atomic<std::uint64_t> discardUpToFrames_{0};

    alignas(64) std::atomic<std::uint64_t> readPosFrames_{0};
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif

} // namespace cutpro::audio
