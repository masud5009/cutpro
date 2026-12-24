#pragma once

#include <cutpro/core/jobs/memory_budget_manager.h>
#include <cutpro/core/result.h>
#include <cutpro/render/rhi/rhi_headers.h>

#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace cutpro::render {

struct TextureBucketKey {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    QRhiTexture::Format format = QRhiTexture::UnknownFormat;
    int flagsMask = 0;

    [[nodiscard]] friend bool operator==(const TextureBucketKey&,
                                         const TextureBucketKey&) noexcept = default;
};

struct TextureBucketKeyHash {
    [[nodiscard]] std::size_t operator()(const TextureBucketKey& k) const noexcept {
        std::size_t h = static_cast<std::size_t>(k.width) * 0x9E3779B185EBCA87ULL;
        h ^= static_cast<std::size_t>(k.height) + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
        h ^= static_cast<std::size_t>(k.format) + 0x517CC1B727220A95ULL + (h << 6) + (h >> 2);
        h ^= static_cast<std::size_t>(k.flagsMask) + (h << 6) + (h >> 2);
        return h;
    }
};

class TexturePool;

// RAII handle returning its leased `QRhiTexture*` to `TexturePool` upon destruction.
class PooledTexture {
public:
    PooledTexture() = default;
    ~PooledTexture();

    PooledTexture(PooledTexture&& other) noexcept;
    PooledTexture& operator=(PooledTexture&& other) noexcept;

    PooledTexture(const PooledTexture&) = delete;
    PooledTexture& operator=(const PooledTexture&) = delete;

    [[nodiscard]] QRhiTexture* get() const noexcept { return texture_; }
    [[nodiscard]] QRhiTexture* operator->() const noexcept { return texture_; }
    [[nodiscard]] explicit operator bool() const noexcept { return texture_ != nullptr; }

    [[nodiscard]] std::uint32_t width() const noexcept { return key_.width; }
    [[nodiscard]] std::uint32_t height() const noexcept { return key_.height; }
    [[nodiscard]] QRhiTexture::Format format() const noexcept { return key_.format; }
    [[nodiscard]] std::size_t byteSize() const noexcept { return byteSize_; }

    void reset();

private:
    friend class TexturePool;
    struct SharedPoolState;

    PooledTexture(std::shared_ptr<SharedPoolState> state,
                  QRhiTexture* texture,
                  TextureBucketKey key,
                  std::size_t byteSize) noexcept;

    std::shared_ptr<SharedPoolState> state_;
    QRhiTexture* texture_ = nullptr;
    TextureBucketKey key_{};
    std::size_t byteSize_ = 0;
};

// Byte-bounded GPU `QRhiTexture` pool recycling textures by `(width, height, format, flags)`.
// Defaults its ceiling to `MemoryBudgetManager` (`192 MB` on 8 GB profile, `384 MB` on 16 GB+).
class TexturePool {
public:
    explicit TexturePool(QRhi* rhi, std::size_t maxBytes);
    TexturePool(QRhi* rhi, const core::MemoryBudgetManager& budgetManager);
    ~TexturePool();

    TexturePool(const TexturePool&) = delete;
    TexturePool& operator=(const TexturePool&) = delete;

    [[nodiscard]] static std::size_t estimateTextureBytes(std::uint32_t width,
                                                          std::uint32_t height,
                                                          QRhiTexture::Format format) noexcept;

    [[nodiscard]] core::Result<PooledTexture> acquire(std::uint32_t width,
                                                      std::uint32_t height,
                                                      QRhiTexture::Format format,
                                                      QRhiTexture::Flags flags = {});

    void setMaxBytes(std::size_t maxBytes);
    // Keeps fewer textures for later than `maxBytes`, which still holds for what one picture needs
    // while it is drawn. So little memory makes drawing slower, but never fails it.
    void setKeepBytes(std::size_t keepBytes);
    void clearIdle();

    [[nodiscard]] std::size_t maxBytes() const;
    [[nodiscard]] std::size_t usedBytes() const;
    [[nodiscard]] std::size_t activeBytes() const;
    [[nodiscard]] std::size_t idleBytes() const;
    [[nodiscard]] std::size_t activeCount() const;
    [[nodiscard]] std::size_t idleCount() const;
    [[nodiscard]] std::uint64_t allocationCount() const;
    [[nodiscard]] std::uint64_t reuseHitCount() const;
    [[nodiscard]] std::uint64_t evictionCount() const;

private:
    std::shared_ptr<PooledTexture::SharedPoolState> state_;
};

} // namespace cutpro::render
