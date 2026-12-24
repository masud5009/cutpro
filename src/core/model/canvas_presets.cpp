#include <cutpro/core/model/canvas_presets.h>

#include <cmath>
#include <numeric>

namespace cutpro::core {

const std::vector<CanvasPresetSpec>& CanvasPresetCatalog::builtInPresets() {
    static const std::vector<CanvasPresetSpec> kPresets = {
        CanvasPresetSpec{
            "16x9_1080p",
            "16:9 HD (1920x1080)",
            "16:9",
            1920,
            1080,
        },
        CanvasPresetSpec{
            "9x16_1080p",
            "9:16 Vertical (1080x1920)",
            "9:16",
            1080,
            1920,
        },
        CanvasPresetSpec{
            "1x1_1080",
            "1:1 Square (1080x1080)",
            "1:1",
            1080,
            1080,
        },
        CanvasPresetSpec{
            "4x5_1080",
            "4:5 Portrait (1080x1350)",
            "4:5",
            1080,
            1350,
        },
        CanvasPresetSpec{
            "21x9_ultrawide",
            "21:9 Cinema (2560x1080)",
            "21:9",
            2560,
            1080,
        },
        CanvasPresetSpec{
            "16x9_4k",
            "16:9 4K UHD (3840x2160)",
            "16:9",
            3840,
            2160,
        },
    };
    return kPresets;
}

const CanvasPresetSpec* CanvasPresetCatalog::findPreset(std::string_view presetId) noexcept {
    for (const CanvasPresetSpec& spec : builtInPresets()) {
        if (spec.id == presetId) {
            return &spec;
        }
    }
    return nullptr;
}

std::string CanvasPresetCatalog::inferAspectLabel(std::uint32_t width, std::uint32_t height) {
    if (width == 0 || height == 0) {
        return "Custom";
    }
    const std::uint32_t g = std::gcd(width, height);
    const std::uint32_t rw = width / g;
    const std::uint32_t rh = height / g;

    if (rw == 16 && rh == 9) return "16:9";
    if (rw == 9 && rh == 16) return "9:16";
    if (rw == 1 && rh == 1) return "1:1";
    if (rw == 4 && rh == 5) return "4:5";
    if (rw == 5 && rh == 4) return "5:4";
    if (rw == 4 && rh == 3) return "4:3";
    if (rw == 3 && rh == 4) return "3:4";
    if ((rw == 21 && rh == 9) || (rw == 64 && rh == 27) || (rw == 43 && rh == 18)) {
        return "21:9";
    }

    const double ratio = static_cast<double>(width) / static_cast<double>(height);
    if (std::abs(ratio - (16.0 / 9.0)) < 0.012) return "16:9";
    if (std::abs(ratio - (9.0 / 16.0)) < 0.010) return "9:16";
    if (std::abs(ratio - 1.0) < 0.008) return "1:1";
    if (std::abs(ratio - 0.8) < 0.008) return "4:5";
    if (std::abs(ratio - (21.0 / 9.0)) < 0.025) return "21:9";

    return "Custom";
}

} // namespace cutpro::core
