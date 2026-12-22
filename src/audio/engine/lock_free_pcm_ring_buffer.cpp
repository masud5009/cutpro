#include <cutpro/audio/engine/lock_free_pcm_ring_buffer.h>

#include <algorithm>
#include <cstring>

namespace cutpro::audio {

LockFreePcmRingBuffer::LockFreePcmRingBuffer(std::size_t capacityFrames, std::uint32_t channels)
    : capacityFrames_(std::max<std::size_t>(1, capacityFrames)),
      channels_(std::max<std::uint32_t>(1, channels)),
      storage_(capacityFrames_ * static_cast<std::size_t>(channels_), 0.0f) {}

std::size_t LockFreePcmRingBuffer::availableToRead() const noexcept {
    const std::uint64_t w = writePosFrames_.load(std::memory_order_acquire);
    const std::uint64_t rRaw = readPosFrames_.load(std::memory_order_acquire);
    const std::uint64_t discard = discardUpToFrames_.load(std::memory_order_acquire);
    const std::uint64_t effectiveRead = std::max(rRaw, discard);
    return (w > effectiveRead) ? static_cast<std::size_t>(w - effectiveRead) : 0U;
}

std::size_t LockFreePcmRingBuffer::availableToWrite() const noexcept {
    const std::uint64_t w = writePosFrames_.load(std::memory_order_acquire);
    const std::uint64_t rRaw = readPosFrames_.load(std::memory_order_acquire);
    const std::size_t occupied = (w >= rRaw) ? static_cast<std::size_t>(w - rRaw) : capacityFrames_;
    return (occupied < capacityFrames_) ? (capacityFrames_ - occupied) : 0U;
}

std::size_t LockFreePcmRingBuffer::write(const float* interleavedSrc,
                                         std::size_t frameCount) noexcept {
    if (interleavedSrc == nullptr || frameCount == 0) {
        return 0;
    }

    const std::uint64_t w = writePosFrames_.load(std::memory_order_relaxed);
    const std::uint64_t rRaw = readPosFrames_.load(std::memory_order_acquire);
    const std::uint64_t discard = discardUpToFrames_.load(std::memory_order_relaxed);
    // Note: until the consumer observes `discard` and advances `readPosFrames_`, we must not
    // overwrite unread slots `[rRaw, w)` that a concurrent `read()` might still be copying!
    (void)discard;

    const std::size_t occupied = (w >= rRaw) ? static_cast<std::size_t>(w - rRaw) : capacityFrames_;
    const std::size_t freeFrames = (occupied < capacityFrames_) ? (capacityFrames_ - occupied) : 0U;
    const std::size_t toWrite = std::min(frameCount, freeFrames);
    if (toWrite == 0) {
        return 0;
    }

    const auto ch = static_cast<std::size_t>(channels_);
    const std::size_t slot = static_cast<std::size_t>(w % capacityFrames_);
    const std::size_t firstFrames = std::min(toWrite, capacityFrames_ - slot);
    const std::size_t secondFrames = toWrite - firstFrames;

    std::memcpy(storage_.data() + slot * ch,
                interleavedSrc,
                firstFrames * ch * sizeof(float));
    if (secondFrames > 0) {
        std::memcpy(storage_.data(),
                    interleavedSrc + firstFrames * ch,
                    secondFrames * ch * sizeof(float));
    }

    writePosFrames_.store(w + toWrite, std::memory_order_release);
    return toWrite;
}

std::size_t LockFreePcmRingBuffer::read(float* interleavedDst, std::size_t maxFrames) noexcept {
    std::uint64_t r = readPosFrames_.load(std::memory_order_relaxed);
    const std::uint64_t discardTarget = discardUpToFrames_.load(std::memory_order_acquire);
    if (r < discardTarget) {
        r = discardTarget;
        readPosFrames_.store(r, std::memory_order_release);
    }

    if (interleavedDst == nullptr || maxFrames == 0) {
        return 0;
    }

    const std::uint64_t w = writePosFrames_.load(std::memory_order_acquire);
    const std::size_t avail = (w > r) ? static_cast<std::size_t>(w - r) : 0U;
    const std::size_t toRead = std::min(maxFrames, avail);
    if (toRead == 0) {
        return 0;
    }

    const auto ch = static_cast<std::size_t>(channels_);
    const std::size_t slot = static_cast<std::size_t>(r % capacityFrames_);
    const std::size_t firstFrames = std::min(toRead, capacityFrames_ - slot);
    const std::size_t secondFrames = toRead - firstFrames;

    std::memcpy(interleavedDst,
                storage_.data() + slot * ch,
                firstFrames * ch * sizeof(float));
    if (secondFrames > 0) {
        std::memcpy(interleavedDst + firstFrames * ch,
                    storage_.data(),
                    secondFrames * ch * sizeof(float));
    }

    readPosFrames_.store(r + toRead, std::memory_order_release);
    return toRead;
}

void LockFreePcmRingBuffer::requestFlush() noexcept {
    const std::uint64_t w = writePosFrames_.load(std::memory_order_relaxed);
    discardUpToFrames_.store(w, std::memory_order_release);
}

void LockFreePcmRingBuffer::clear() noexcept {
    writePosFrames_.store(0, std::memory_order_relaxed);
    discardUpToFrames_.store(0, std::memory_order_relaxed);
    readPosFrames_.store(0, std::memory_order_release);
}

} // namespace cutpro::audio
