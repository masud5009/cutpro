#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/core/time/rational_time.h>
#include <cutpro/render/graph/render_types.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutpro::render {

struct BuiltInStickerInfo {
    std::string stickerId;
    std::string displayName;
    bool animated = false;
    std::string category = "Stickers";
    std::string keywords; // More words the search finds it by
    std::string svgName;  // Drawing in assets/stickers, without ".svg"
};

// Thread-safe, strictly byte-bounded LRU sticker loader & animated frame sampler (`Qt6::Gui` only).
// - Supports static stickers (`PNG`, `JPEG`, `SVG`, `BMP`, `ICO`), multi-frame animated `GIF`
//   (via `QImageReader` per-frame delays), `.json` sprite-sheet descriptors, and built-in vector/animated
//   starter stickers (`builtin:rec_badge`, `builtin:star_burst`, `builtin:arrow_highlight`, `builtin:pulse_ring`).
class StickerCache {
public:
    explicit StickerCache(std::size_t maxCacheBytes = 32ULL * 1024ULL * 1024ULL);

    [[nodiscard]] static std::vector<BuiltInStickerInfo> builtInStickers();
    [[nodiscard]] static std::vector<std::string> supportedImageFormats();

    [[nodiscard]] std::shared_ptr<const RgbaImageFrame> sampleFrame(
        const core::StickerClipSource& source,
        const core::RationalTime& clipLocalTime,
        const std::filesystem::path& resolvedAssetPath = {});

    [[nodiscard]] core::Vec2 measureNormalizedSize(
        const core::StickerClipSource& source,
        const std::filesystem::path& resolvedAssetPath = {},
        std::uint32_t sequenceWidth = 1920,
        std::uint32_t sequenceHeight = 1080);

    void setMaxBytes(std::size_t maxBytes);
    void clear();

    [[nodiscard]] std::size_t maxBytes() const;
    [[nodiscard]] std::size_t usedBytes() const;
    [[nodiscard]] std::size_t entryCount() const;
    [[nodiscard]] std::uint64_t hitCount() const;
    [[nodiscard]] std::uint64_t missCount() const;
    [[nodiscard]] std::uint64_t evictionCount() const;

private:
    struct DecodedAnimationSequence {
        std::vector<std::shared_ptr<const RgbaImageFrame>> frames;
        std::vector<double> cumulativeEndSeconds;
        double totalDurationSeconds = 0.0;

        [[nodiscard]] std::size_t byteSize() const noexcept {
            std::size_t total = 0;
            for (const auto& f : frames) {
                if (f) total += f->byteSize();
            }
            return total;
        }
    };

    struct CacheEntry {
        DecodedAnimationSequence sequence;
        std::list<std::string>::iterator lruIt;
    };

    void evictUntilFitsLocked(std::size_t incomingBytes);
    [[nodiscard]] static DecodedAnimationSequence decodeStickerSource(
        const std::string& stickerId,
        const std::filesystem::path& filePath);

    mutable std::mutex mutex_;
    std::size_t maxBytes_ = 0;
    std::size_t usedBytes_ = 0;
    std::list<std::string> lruKeys_;
    std::unordered_map<std::string, CacheEntry> cache_;
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
    std::uint64_t evictions_ = 0;
};

[[nodiscard]] StickerCache& sharedStickerCache();

} // namespace cutpro::render
