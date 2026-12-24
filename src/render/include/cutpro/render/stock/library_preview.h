#pragma once

#include <cutpro/core/result.h>
#include <cutpro/core/serialization/template_serializer.h>
#include <cutpro/render/rhi/readback_helper.h>

#include <cstdint>
#include <memory>
#include <string_view>

namespace cutpro::render {

// Draws the cards of the library with the same shaders as the program monitor, on scenes from the
// stock library. `position` runs from 0 to 1 over the item: the loop of a stock video, the length of
// a template, two seconds of an effect, or a transition from before to after the cut.
// Owns its GPU context; create, use and destroy it on one thread.
class LibraryPreviewRenderer {
public:
    [[nodiscard]] static core::Result<std::unique_ptr<LibraryPreviewRenderer>> create();
    ~LibraryPreviewRenderer();

    LibraryPreviewRenderer(const LibraryPreviewRenderer&) = delete;
    LibraryPreviewRenderer& operator=(const LibraryPreviewRenderer&) = delete;

    using Frame = core::Result<ReadbackRgbaFrame>;
    [[nodiscard]] Frame stock(std::string_view id, std::uint32_t width, std::uint32_t height, double position);
    [[nodiscard]] Frame filter(std::string_view id, std::uint32_t width, std::uint32_t height);
    [[nodiscard]] Frame colorGrade(const core::ColorGrade& grade, std::uint32_t width, std::uint32_t height);
    [[nodiscard]] Frame effect(std::string_view id, std::uint32_t width, std::uint32_t height, double position);
    [[nodiscard]] Frame transition(std::string_view id, std::uint32_t width, std::uint32_t height, double position);
    // Every slot of the template shows a stock picture. `height` follows from the template's shape.
    [[nodiscard]] Frame videoTemplate(const core::TemplatePackage& package, std::uint32_t width, double position);

private:
    LibraryPreviewRenderer();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Stock picture that stands in for the user's media in slot `index` of a template.
[[nodiscard]] std::string_view sampleStockFor(std::string_view templateCategory, std::size_t index) noexcept;

} // namespace cutpro::render
