#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

struct CanvasPresetSpec {
    std::string id;
    std::string displayName;
    std::string aspectLabel;
    std::uint32_t width = 1920;
    std::uint32_t height = 1080;
};

class CanvasPresetCatalog {
public:
    [[nodiscard]] static const std::vector<CanvasPresetSpec>& builtInPresets();
    [[nodiscard]] static const CanvasPresetSpec* findPreset(std::string_view presetId) noexcept;

    // Infers standard aspect labels ("16:9", "9:16", "1:1", "4:5", "4:3", "3:4", "21:9")
    // or returns "Custom" for non-standard arbitrary W x H dimensions.
    [[nodiscard]] static std::string inferAspectLabel(std::uint32_t width,
                                                      std::uint32_t height);
};

} // namespace cutpro::core
