#pragma once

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

// Thread-safe, strictly byte-bounded LRU cache of PNG / JPEG / BMP wipe mattes decoded to
// single-channel `R8` planes. Keyed by `(canonical path, size, mtime)`, so editing the image on
// disk reloads it. Undecodable files are remembered too, so a bad matte is not re-read per frame.
class LumaMatteCache {
public:
    // Larger images are scaled down to this longest side; a wipe gradient gains nothing above it.
    static constexpr int kMaxDimension = 1920;

    explicit LumaMatteCache(std::size_t maxBytes = 16ULL * 1024ULL * 1024ULL);

    [[nodiscard]] std::size_t maxBytes() const noexcept;
    void setMaxBytes(std::size_t maxBytes);
    [[nodiscard]] std::size_t usedBytes() const noexcept;
    [[nodiscard]] std::size_t entryCount() const noexcept;
    void clear();

    [[nodiscard]] core::Result<std::shared_ptr<const R8MattePlane>> getOrLoad(
        const std::filesystem::path& imagePath);

private:
    struct CacheEntry {
        std::shared_ptr<const R8MattePlane> payload; // Null = known undecodable
        std::size_t byteSize = 0;
        std::uint64_t lastAccessTick = 0;
    };

    void insertLocked(const std::string& key, std::shared_ptr<const R8MattePlane> payload);
    void evictToBudgetLocked();

    mutable std::mutex mutex_;
    std::size_t maxBytes_;
    std::size_t usedBytes_ = 0;
    std::uint64_t accessCounter_ = 1;
    std::unordered_map<std::string, CacheEntry> entries_;
};

// Shared process-wide matte cache (`16 MB` cap) used by `RenderGraphCompiler`.
[[nodiscard]] LumaMatteCache& sharedLumaMatteCache();

} // namespace cutpro::render
