#pragma once

#include <cutpro/core/math/cube_lut.h>
#include <cutpro/core/result.h>
#include <cutpro/render/graph/render_types.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace cutpro::render {

// Thread-safe, strictly byte-bounded LRU cache of parsed `.cube` 3D LUTs packed into portable
// 2D strip atlases (`width = N * N`, `height = N`) in both IEEE 754 `RGBA16F` and `RGBA8` formats.
// Keyed by `(canonical UTF-8 path, fileSize, lastWriteTime)` so modifying a `.cube` file on disk
// automatically reloads it without stale textures.
class CubeLutCache {
public:
    explicit CubeLutCache(std::size_t maxBytes = 16ULL * 1024ULL * 1024ULL);

    [[nodiscard]] std::size_t maxBytes() const noexcept;
    void setMaxBytes(std::size_t maxBytes);
    [[nodiscard]] std::size_t usedBytes() const noexcept;
    [[nodiscard]] std::size_t entryCount() const noexcept;
    void clear();

    // Packs an in-memory `core::CubeLut` directly into a `PackedCubeLut2D` (useful for tests
    // and synthetic LUT benchmarks without touching disk).
    [[nodiscard]] static std::shared_ptr<const PackedCubeLut2D> packCubeLut(
        const core::CubeLut& lut,
        std::string cacheKey = "inline");

    // Loads & caches a `.cube` file from `lutPath`, returning `Error` if invalid/missing.
    [[nodiscard]] core::Result<std::shared_ptr<const PackedCubeLut2D>> getOrLoad(
        const std::filesystem::path& lutPath);

private:
    struct CacheEntry {
        std::shared_ptr<const PackedCubeLut2D> payload;
        std::size_t byteSize = 0;
        std::uint64_t lastAccessTick = 0;
    };

    void evictToBudgetLocked();

    mutable std::mutex mutex_;
    std::size_t maxBytes_ = 16ULL * 1024ULL * 1024ULL;
    std::size_t usedBytes_ = 0;
    std::uint64_t accessCounter_ = 1;
    std::unordered_map<std::string, CacheEntry> entries_;
};

// Shared process-wide bounded `.cube` LUT cache (`16 MB` default cap) used by `RenderGraphCompiler`.
[[nodiscard]] CubeLutCache& sharedCubeLutCache();

} // namespace cutpro::render
