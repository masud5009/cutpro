#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

enum class DesignKind : std::uint8_t {
    Collage = 0,
    Combine = 1,
    Poster = 2,
    Thumbnail = 3,
    Meme = 4,
    Logo = 5,
};

enum class DesignShape : std::uint8_t {
    Rectangle = 0,
    Rounded = 1, // Corner radius `DesignElement::corner`
    Ellipse = 2,
    Triangle = 3,
    Hexagon = 4,
    Star = 5,
    Heart = 6,
    Shield = 7,
    Drop = 8,
};

enum class DesignColor : std::uint8_t {
    Background = 0,
    Primary = 1,
    Accent = 2,
    Ink = 3,       // Text on the background
    OnPrimary = 4, // Text on primary shapes
    White = 5,
    Black = 6,
};

struct DesignPalette {
    std::string id;
    std::string name;
    ColorRGBA background;
    ColorRGBA primary;
    ColorRGBA accent;
    ColorRGBA ink;
    ColorRGBA onPrimary;

    [[nodiscard]] ColorRGBA color(DesignColor role) const noexcept;
};

enum class DesignElementType : std::uint8_t {
    Shape = 0,
    Photo = 1,
    Text = 2,
};

// One layer of a design. Boxes are fractions of the canvas.
struct DesignElement {
    DesignElementType type = DesignElementType::Shape;
    RectF box{};
    DesignShape shape = DesignShape::Rectangle;
    DesignColor color = DesignColor::Primary;
    float opacity = 1.0f;
    float corner = 0.0f; // Fraction of the canvas' shorter side
    float rotation = 0.0f;
    BlendMode blend = BlendMode::Normal;
    // Text only
    TextAlignment align = TextAlignment::Center;
    std::string font = "Segoe UI";
    std::string sample;
    bool bold = true;
    bool upperCase = false;
    float letterSpacing = 0.0f;
    float stroke = 0.0f; // Black contour, in pixels at a canvas height of 1080
    int maxLines = 2;
};

struct DesignTemplate {
    std::string id;
    std::string name;
    DesignKind kind = DesignKind::Collage;
    std::uint32_t width = 1080;
    std::uint32_t height = 1080;
    std::string paletteId = "clean";
    std::vector<DesignElement> elements; // Bottom to top

    [[nodiscard]] int photoCount() const noexcept;
    [[nodiscard]] int textCount() const noexcept;
};

class DesignCatalog {
public:
    [[nodiscard]] static const std::vector<DesignTemplate>& templates();
    [[nodiscard]] static const DesignTemplate* find(std::string_view id) noexcept;
    [[nodiscard]] static const std::vector<DesignPalette>& palettes();
    [[nodiscard]] static const DesignPalette& palette(std::string_view id) noexcept; // The first one when unknown
    [[nodiscard]] static std::string kindName(DesignKind kind);
};

// Width and height of a text block as fractions of the canvas.
using DesignTextMeasure = std::function<Vec2(const TextClipSource&, std::uint32_t width, std::uint32_t height)>;

struct DesignRequest {
    DesignSettings settings;
    std::vector<AssetId> photos;     // An empty or missing id leaves the cell open
    std::vector<std::string> texts;  // In the order of the template's texts; empty: the sample
    std::uint32_t width = 0;         // 0: the size of the template
    std::uint32_t height = 0;
};

struct BuiltDesign {
    Sequence sequence;
    std::vector<MediaAsset> placeholders; // For the open cells
};

// Builds the design as a sequence with one layer per track, so every part stays editable. With
// `previous`, the photos and texts of that design move over with their looks, and layers that
// were added by hand stay on top.
[[nodiscard]] Result<BuiltDesign> buildDesign(const Project& project,
                                              const DesignRequest& request,
                                              SequenceId id,
                                              const DesignTextMeasure& measure,
                                              const Sequence* previous = nullptr);

// Photos and texts of a design, as they are now.
[[nodiscard]] std::vector<AssetId> designPhotos(const Sequence& design);
[[nodiscard]] std::vector<std::string> designTexts(const Sequence& design);
[[nodiscard]] bool isOpenDesignPhoto(const Clip& clip); // A cell that still waits for its photo

// Scales and crops `clip` so that a `mediaWidth` x `mediaHeight` picture fills `cell` (fractions of
// the canvas), and gives it the cell's shape.
void fitPhotoToCell(Clip& clip,
                    std::uint32_t mediaWidth,
                    std::uint32_t mediaHeight,
                    std::uint32_t canvasWidth,
                    std::uint32_t canvasHeight,
                    const RectF& cell,
                    DesignShape shape,
                    float cornerPx);

// Puts another picture into the cell that `clip` fills now.
[[nodiscard]] Result<void> replaceDesignPhoto(const Project& project, Sequence& design, const ClipId& clipId, const AssetId& photo);

// Outline of a shape in [0 .. 1] coordinates. `cornerX`/`cornerY` are used by `Rounded`.
[[nodiscard]] BezierPath designShapePath(DesignShape shape, float cornerX = 0.0f, float cornerY = 0.0f);

// Replaces a whole sequence and adds the assets it needs, as one undo step.
class ReplaceSequenceCommand final : public ICommand {
public:
    ReplaceSequenceCommand(Sequence next, std::vector<MediaAsset> assets, std::string mergeKey, std::string description);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override { return description_; }
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    Sequence next_;
    std::vector<MediaAsset> assets_;
    std::string mergeKey_;
    std::string description_;
    std::optional<Sequence> before_;
    std::vector<AssetId> added_;
};

} // namespace cutpro::core
