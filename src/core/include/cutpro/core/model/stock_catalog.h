#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/sequence.h>
#include <cutpro/core/result.h>

#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace cutpro::core {

enum class StockKind : std::uint8_t {
    Video = 0,
    Image = 1,
};

// Which shader draws the scene; `StockItem::scene` counts within one of them.
enum class StockShader : std::uint8_t {
    Nature = 0,
    Abstract = 1,
    Light = 2,
    Texture = 3,
};

// One picture or looping clip that CutPro draws itself, in any size and without other people's media.
struct StockItem {
    std::string_view id;
    std::string_view name;
    StockKind kind = StockKind::Video;
    std::string_view category;
    std::string_view keywords;
    StockShader shader = StockShader::Nature;
    int scene = 0;
    std::array<std::uint32_t, 4> colors{}; // 0xRRGGBB
    float seed = 1.0f;
    float scale = 1.0f;
    float amount = 1.0f;
    double seconds = 0.0;  // Length of the loop; 0 for pictures
    bool overlay = false;  // Drawn on black, to be laid over a video with the Screen blend mode
    float still = 0.0f;    // Loop position [0 .. 1) of the preview picture
};

inline constexpr int kStockFramesPerSecond = 30;
inline constexpr std::string_view kStockLicense =
    "CutPro built-in stock, drawn on this computer. Free to use, no credit needed.";

[[nodiscard]] std::span<const StockItem> stockLibrary() noexcept;
[[nodiscard]] const StockItem* findStockItem(std::string_view id) noexcept;
[[nodiscard]] std::vector<std::string_view> stockCategories(StockKind kind);
// Matches every word of `query` in name, category and keywords. An empty category or "All" is any.
[[nodiscard]] std::vector<const StockItem*> searchStock(StockKind kind,
                                                        std::string_view category,
                                                        std::string_view query);

// Files are drawn in one of three shapes, so the library's folder can only grow to a known size.
enum class StockShape : std::uint8_t {
    Landscape = 0, // 1920 x 1080
    Portrait = 1,  // 1080 x 1920
    Square = 2,    // 1440 x 1440
};
[[nodiscard]] StockShape stockShapeFor(std::uint32_t canvasWidth, std::uint32_t canvasHeight) noexcept;
struct StockSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};
[[nodiscard]] StockSize stockSize(StockShape shape) noexcept;
[[nodiscard]] std::string_view stockShapeName(StockShape shape) noexcept;

// Case-insensitive: every word of `query` appears in one of `fields`. Used by the library searches.
[[nodiscard]] bool matchesAllWords(std::string_view query, std::span<const std::string_view> fields);

// Puts a picture or clip above everything that plays at the same time, on a free video track or a
// new one. Returns the id of the track.
[[nodiscard]] Result<TrackId> placeClipOnTop(Sequence& sequence, Clip clip);
// Puts it after the last clip of the first unlocked video track.
[[nodiscard]] Result<TrackId> placeClipAtEnd(Sequence& sequence, Clip clip);

} // namespace cutpro::core
