#pragma once

#include <cutpro/core/serialization/template_serializer.h>

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace cutpro::core {

struct VideoTemplateInfo {
    std::string_view id;
    std::string_view name;
    std::string_view category;
    std::string_view description;
    std::string_view keywords;
    std::uint32_t width = 1920;
    std::uint32_t height = 1080;
    std::string_view musicId; // Item of the sound library that the cuts follow
    double bpm = 120.0;       // Tempo of that music
    double stillSeconds = 1.6; // Moment shown on the card
};

// Ready-made videos: places for the user's media with transitions, looks, titles and stickers.
// Everything stays editable after a template is applied.
[[nodiscard]] std::span<const VideoTemplateInfo> videoTemplates() noexcept;
[[nodiscard]] const VideoTemplateInfo* findVideoTemplate(std::string_view id) noexcept;
[[nodiscard]] Result<TemplatePackage> buildVideoTemplate(std::string_view id);

// Categories in the order the browser shows them.
[[nodiscard]] std::span<const std::string_view> videoTemplateCategories() noexcept;
// The same for templates from files and earlier versions, whose category had another name.
[[nodiscard]] std::string_view browserCategoryOf(const TemplateManifest& manifest) noexcept;

} // namespace cutpro::core
