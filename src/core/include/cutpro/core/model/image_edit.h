#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/ids.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace cutpro::core {

// A brush stroke on a picture. Points are fractions of the picture's width and height.
struct ImageStroke {
    static constexpr std::size_t kMaxPoints = 4096;
    static constexpr float kMinRadius = 0.002f;
    static constexpr float kMaxRadius = 0.25f;

    std::vector<Vec2> points;
    float radius = 0.03f; // Fraction of the picture's longer side

    [[nodiscard]] friend bool operator==(const ImageStroke&, const ImageStroke&) noexcept = default;
};

enum class ImageBackgroundMode : std::uint8_t {
    Keep = 0,
    Transparent = 1,
    Color = 2,
    Gradient = 3, // `color` at the top, `color2` at the bottom
    Blur = 4,
    Picture = 5,
};

enum class CutoutSubject : std::uint8_t {
    Main = 0,
    Face = 1, // The largest face with its hair, cut out along an oval
};

struct ImageEnhance {
    float autoTone = 0.0f; // Every amount is [0 .. 1]
    float denoise = 0.0f;
    float detail = 0.0f;
    float lowLight = 0.0f;

    [[nodiscard]] friend bool operator==(const ImageEnhance&, const ImageEnhance&) noexcept = default;
};

struct FaceRetouch {
    float smooth = 0.0f; // Every amount is [0 .. 1]
    float evenTone = 0.0f;
    float brighten = 0.0f;
    float whitenTeeth = 0.0f;
    float brightenEyes = 0.0f;
    float enlargeEyes = 0.0f;
    float slimFace = 0.0f;

    [[nodiscard]] friend bool operator==(const FaceRetouch&, const FaceRetouch&) noexcept = default;
};

// Every amount is [-1 .. 1]; the figure is found from the largest face.
struct BodyRetouch {
    float slim = 0.0f;
    float waist = 0.0f;
    float legs = 0.0f; // Positive: longer
    float shoulders = 0.0f; // Positive: wider

    [[nodiscard]] friend bool operator==(const BodyRetouch&, const BodyRetouch&) noexcept = default;
};

struct ImageBackground {
    static constexpr float kMaxBlur = 1.0f;

    ImageBackgroundMode mode = ImageBackgroundMode::Keep;
    CutoutSubject subject = CutoutSubject::Main;
    ColorRGBA color{1.0f, 1.0f, 1.0f, 1.0f};
    ColorRGBA color2{0.62f, 0.72f, 0.90f, 1.0f};
    float blur = 0.5f;
    float feather = 0.2f; // [0 .. 1] edge softness
    std::filesystem::path picture;
    std::vector<ImageStroke> keepStrokes;
    std::vector<ImageStroke> dropStrokes;

    [[nodiscard]] friend bool operator==(const ImageBackground&, const ImageBackground&) noexcept = default;
};

// Everything done to the pixels of a picture. It is always applied to the original in this order:
// removal, enhancement, face, body, size, background. So every step stays adjustable.
struct ImageEdit {
    static constexpr std::size_t kMaxStrokes = 256;
    static constexpr std::uint32_t kMaxSide = 7680;

    AssetId sourceAssetId; // The original picture

    std::vector<ImageStroke> removeStrokes;
    bool removeText = false;
    ImageEnhance enhance{};
    FaceRetouch face{};
    BodyRetouch body{};
    std::uint32_t upscale = 1; // 1, 2, 3 or 4
    std::uint32_t resizeWidth = 0; // 0: not resized, or follows the other side
    std::uint32_t resizeHeight = 0;
    ImageBackground background{};

    [[nodiscard]] bool changesNothing() const {
        ImageEdit plain;
        plain.sourceAssetId = sourceAssetId;
        if (background.mode == ImageBackgroundMode::Keep) {
            plain.background = background;
        }
        return *this == plain;
    }

    [[nodiscard]] friend bool operator==(const ImageEdit&, const ImageEdit&) noexcept = default;
};

// Brings every amount, stroke and size into its allowed range.
void clampImageEdit(ImageEdit& edit);

// Final size of a `width` x `height` picture after `upscale` and the resize fields. The result
// never exceeds `ImageEdit::kMaxSide` on a side; the shape is kept unless both sides are given.
struct ImageSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;

    [[nodiscard]] friend bool operator==(const ImageSize&, const ImageSize&) noexcept = default;
};
[[nodiscard]] ImageSize editedImageSize(const ImageEdit& edit, std::uint32_t width, std::uint32_t height) noexcept;

} // namespace cutpro::core
