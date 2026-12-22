#pragma once

#include <cutpro/core/math/color_space.h>
#include <cutpro/core/time/rational.h>
#include <cutpro/core/time/time_range.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::export_engine {

enum class ExportContainer : std::uint8_t {
    Mp4 = 0,
    Wav = 1,
    M4a = 2,
};

enum class VideoCodecPreference : std::uint8_t {
    H264 = 0,
    Hevc = 1,
    None = 2, // Audio-only export
};

enum class AudioCodecPreference : std::uint8_t {
    Aac = 0,
    PcmS16Le = 1,
    None = 2, // Silent / video-only export
};

enum class HwEncoderPreference : std::uint8_t {
    Auto = 0,     // Priority: QSV -> AMF -> Windows Media Foundation (strictly LGPL/OS)
    ForceQSV = 1,
    ForceAMF = 2,
    ForceMF = 3,
};

struct ExportSettings {
    std::filesystem::path outputPath;
    std::optional<core::TimeRange> exportRange; // Defaults to [0, sequence.totalDuration())

    std::uint32_t width = 1920;
    std::uint32_t height = 1080;
    core::Rational frameRate = core::kRate30;

    ExportContainer container = ExportContainer::Mp4;
    VideoCodecPreference videoCodec = VideoCodecPreference::H264;
    AudioCodecPreference audioCodec = AudioCodecPreference::Aac;
    HwEncoderPreference hwPreference = HwEncoderPreference::Auto;

    std::uint64_t videoBitrateBps = 12'000'000ULL;
    std::uint64_t audioBitrateBps = 192'000ULL;
    std::uint32_t sampleRate = 48000;
    std::uint32_t gopSize = 60;

    core::ColorSpace colorSpace = core::ColorSpace::bt709Limited();
    bool includeAudio = true;
    bool fastStart = true; // Relocates MP4/M4A moov atom to front for instant web/player start

    [[nodiscard]] bool hasVideo() const noexcept {
        return container == ExportContainer::Mp4 && videoCodec != VideoCodecPreference::None;
    }

    [[nodiscard]] bool hasAudio() const noexcept {
        return includeAudio && audioCodec != AudioCodecPreference::None;
    }
};

struct ExportPreset {
    std::string id;
    std::string name;
    std::string description;
    std::string recommendedExtension;
    ExportSettings settings;
};

class ExportPresetRegistry {
public:
    ExportPresetRegistry();

    [[nodiscard]] const std::vector<ExportPreset>& presets() const noexcept { return presets_; }
    [[nodiscard]] std::optional<ExportPreset> findPreset(std::string_view presetId) const;

    // Returns `ExportSettings` initialized from `presetId` with `outputPath` set.
    [[nodiscard]] std::optional<ExportSettings> makeSettingsFromPreset(
        std::string_view presetId,
        const std::filesystem::path& outputPath) const;

private:
    std::vector<ExportPreset> presets_;
};

} // namespace cutpro::export_engine
