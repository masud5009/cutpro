#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/render/graph/render_types.h>

#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

namespace cutpro::render {

// Thread-safe, strictly byte-bounded LRU rich-text rasterizer (`Qt6::Gui` only — zero Widgets/QML).
// - Uses `QTextLayout` (HarfBuzz + DirectWrite) for complex-script shaping (Bangla, Indic, Arabic, Emoji).
// - Uses `QTextBoundaryFinder(Grapheme)` so `Typewriter` reveal never splits grapheme clusters.
// - Supports CapCut-style active `TimedWord` accent color + rounded highlight pill at `clipLocalTime`.
// - Renders rounded background boxes, separable box-blurred drop shadows, HarfBuzz glyph-outline
//   vector strokes (`QRawFont::pathForGlyph` under fill), and anti-aliased fill into premultiplied `RGBA8`.
// - Title design: outer outline, gradient fill, beveled 3D extrusion, second-line style, accent bars.
// - `CaptionStyle::unitAnimation` poses each letter / word / line inside the full, already laid out
//   text, so words never re-wrap while they appear.
class TextRasterizer {
public:
    explicit TextRasterizer(std::size_t maxCacheBytes = 32ULL * 1024ULL * 1024ULL);

    [[nodiscard]] std::shared_ptr<const RgbaImageFrame> rasterize(
        const core::TextClipSource& source,
        float visibleCharRatio,
        std::uint32_t targetCanvasWidth,
        std::uint32_t targetCanvasHeight,
        std::optional<core::RationalTime> clipLocalTime = std::nullopt,
        std::optional<core::RationalTime> clipDuration = std::nullopt);

    // Renders and caches a studio-styled visual slate card (`"Drop Media Here"` + `slotLabel`)
    // for unfilled template `PlaceholderSlot` clips so headless tests, viewport preview, and
    // export all show a crisp visual placeholder instead of a blank black frame.
    [[nodiscard]] std::shared_ptr<const RgbaImageFrame> rasterizePlaceholderSlate(
        const std::string& slotLabel,
        const std::string& slotHint,
        std::uint32_t targetCanvasWidth,
        std::uint32_t targetCanvasHeight);

    // Returns normalized `(width / seqW, height / seqH)` bounding box size for viewport gizmos.
    [[nodiscard]] core::Vec2 measureNormalizedSize(const core::TextClipSource& source,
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
    struct CacheEntry {
        std::shared_ptr<const RgbaImageFrame> frame;
        std::list<std::string>::iterator lruIt;
    };

    void evictUntilFitsLocked(std::size_t incomingBytes);

    mutable std::mutex mutex_;
    std::size_t maxBytes_ = 0;
    std::size_t usedBytes_ = 0;
    std::list<std::string> lruKeys_; // Front = MRU, Back = LRU
    std::unordered_map<std::string, CacheEntry> cache_;
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
    std::uint64_t evictions_ = 0;
};

[[nodiscard]] TextRasterizer& sharedTextRasterizer();

} // namespace cutpro::render
