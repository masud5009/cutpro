#pragma once

#include <cutpro/core/result.h>
#include <cutpro/export/presets/export_settings.h>

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace cutpro::export_engine {

enum class RateMode : std::uint8_t {
    Quality = 0,  // The bitrate follows from the quality, size, frame rate and codec
    Bitrate = 1,
    FileSize = 2, // The file stays below a size, with fewer pixels if it has to
};

// What the user picks. It says nothing about the shape: a file always looks like the preview.
struct ExportOptions {
    ExportContainer container = ExportContainer::Mp4;
    VideoCodecPreference videoCodec = VideoCodecPreference::H264;
    std::uint32_t shortSide = 0;      // 1080 for "1080p", also when upright; 0: as the source
    core::Rational frameRate{0, 1};   // 0: as the source
    RateMode rateMode = RateMode::Quality;
    int quality = 60;                 // 0 to 100
    double bitrateMbps = 12.0;
    double fileMegabytes = 25.0;      // Of 1,000,000 bytes
    std::uint32_t audioKbps = 192;
    bool includeAudio = true;

    [[nodiscard]] bool audioOnly() const noexcept {
        return container == ExportContainer::M4a || container == ExportContainer::Wav;
    }
    [[nodiscard]] friend bool operator==(const ExportOptions&, const ExportOptions&) noexcept = default;
};

// What is exported or converted.
struct ExportSource {
    std::uint32_t width = 1920;
    std::uint32_t height = 1080;
    core::Rational frameRate = core::kRate30;
    double seconds = 0.0;
    std::uint64_t videoBitrateBps = 0; // Of a file: more than it had cannot make it look better. 0: unknown
    VideoCodecPreference videoCodec = VideoCodecPreference::H264; // That the bitrate belongs to
};

inline constexpr std::array<std::uint32_t, 5> kShortSides{480, 720, 1080, 1440, 2160};
inline const std::array<core::Rational, 8> kFrameRates{core::Rational{24000, 1001}, core::Rational{24, 1}, core::Rational{25, 1},
                                                           core::Rational{30000, 1001}, core::Rational{30, 1}, core::Rational{50, 1},
                                                           core::Rational{60000, 1001}, core::Rational{60, 1}};
inline constexpr double kMinBitrateMbps = 0.3;
inline constexpr double kMaxBitrateMbps = 200.0;

struct PictureSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    [[nodiscard]] friend bool operator==(const PictureSize&, const PictureSize&) noexcept = default;
};

// The codecs a container can hold, best known first. Empty for sound files.
[[nodiscard]] std::span<const VideoCodecPreference> codecsOf(ExportContainer container) noexcept;
[[nodiscard]] std::string_view codecName(VideoCodecPreference codec) noexcept;
[[nodiscard]] std::string_view extensionOf(ExportContainer container) noexcept;

// Keeps the shape, with even sides. `shortSide` 0 keeps the size.
[[nodiscard]] PictureSize scaledSize(std::uint32_t width, std::uint32_t height, std::uint32_t shortSide) noexcept;
// Files of phones have rates such as 29.87: the closest usual rate when it is within 1%.
[[nodiscard]] core::Rational usualFrameRate(core::Rational rate) noexcept;

// Clamps the numbers and replaces a codec that the container cannot hold.
[[nodiscard]] ExportOptions normalized(ExportOptions options) noexcept;

[[nodiscard]] std::uint64_t bitrateForQuality(VideoCodecPreference codec, PictureSize size, core::Rational frameRate, int quality) noexcept;

// Everything but the output path. Fails when a file cannot be made that small.
[[nodiscard]] core::Result<ExportSettings> resolveExport(const ExportOptions& options, const ExportSource& source);

[[nodiscard]] std::uint64_t estimatedBytes(const ExportSettings& settings, double seconds) noexcept;

} // namespace cutpro::export_engine
