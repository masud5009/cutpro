#pragma once

#include <cutpro/core/result.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace cutpro::render {

// Process-wide registry of user fonts, shared by the text rasterizer (preview and export) and the UI.
// Registered fonts stay loaded until the process exits, so their total size is capped.
class FontRegistry {
public:
    static constexpr std::size_t kMaxFontFileBytes = 48ULL * 1024ULL * 1024ULL;
    static constexpr std::size_t kMaxTotalFontBytes = 128ULL * 1024ULL * 1024ULL;

    // Makes a TrueType / OpenType font usable by family name and returns those names. Registering
    // the same bytes again is a cheap no-op. Call on the GUI thread.
    [[nodiscard]] static core::Result<std::vector<std::string>> registerFont(
        std::span<const std::uint8_t> fontFile);

    // True for fonts registered here and for fonts installed on this computer.
    [[nodiscard]] static bool isFamilyAvailable(const std::string& family);

    [[nodiscard]] static std::size_t totalBytes();
    // Grows with every newly registered font.
    [[nodiscard]] static int generation() noexcept;
};

} // namespace cutpro::render
