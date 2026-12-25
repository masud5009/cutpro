#pragma once

#include <cutpro/core/math/color_space.h>
#include <cutpro/core/time/rational.h>
#include <cutpro/core/time/time_range.h>

#include <cstdint>
#include <filesystem>
#include <optional>

namespace cutpro::export_engine {

enum class ExportContainer : std::uint8_t {
    Mp4 = 0,
    Wav = 1,
    M4a = 2,
    Mov = 3,
};

enum class VideoCodecPreference : std::uint8_t {
    H264 = 0,
    Hevc = 1,
    None = 2, // Audio-only export
    ProRes = 3, // MOV only
    Av1 = 4,    // MP4 only, needs a graphics chip that can encode it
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

enum class ProResProfile : std::uint8_t {
    Light = 1,
    Standard = 2,
    High = 3,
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
    ProResProfile proResProfile = ProResProfile::Standard;

    std::uint64_t videoBitrateBps = 12'000'000ULL; // ProRes follows its profile instead
    std::uint64_t audioBitrateBps = 192'000ULL;
    std::uint32_t sampleRate = 48000;
    std::uint32_t gopSize = 60;
    std::uint64_t maxFileBytes = 0; // Encodes again with less when the file comes out larger; 0: any size

    core::ColorSpace colorSpace = core::ColorSpace::bt709Limited();
    // For a file that stands in for the preview: reads no more pixels than the picture has, like the
    // preview does, and keeps little in memory. Never for a file that the user keeps.
    bool forPreview = false;
    bool previewFromProxies = false; // Only together with `forPreview`
    bool includeAudio = true;
    bool fastStart = true; // Relocates MP4/MOV/M4A moov atom to front for instant web/player start
    bool allowOverwrite = true; // False refuses to replace an existing file on disk
    bool failOnMissingMedia = false; // True fails when a clip's original media file is missing on disk
    std::filesystem::path appDataRoot; // Optional app-data root for object-removal cache and installed models

    [[nodiscard]] bool hasVideo() const noexcept {
        return (container == ExportContainer::Mp4 || container == ExportContainer::Mov) &&
               videoCodec != VideoCodecPreference::None;
    }

    [[nodiscard]] bool hasAudio() const noexcept {
        return includeAudio && audioCodec != AudioCodecPreference::None;
    }
};

} // namespace cutpro::export_engine
