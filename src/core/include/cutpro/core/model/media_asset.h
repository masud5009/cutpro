#pragma once

#include <cutpro/core/math/color_space.h>
#include <cutpro/core/math/log_color_space.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/image_edit.h>
#include <cutpro/core/time/rational_time.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace cutpro::core {

enum class MediaKind : std::uint8_t {
    Video = 0,
    Audio = 1,
    VideoAudio = 2,
    Image = 3,
    Lut = 4,
    Sticker = 5,
    Font = 6,
};

enum class ProxyStatus : std::uint8_t {
    None = 0,
    Queued = 1,
    Generating = 2,
    Ready = 3,
    Failed = 4,
};

struct VideoStreamInfo {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    Rational nominalFps{30, 1};
    bool isVfr = false;
    std::string pixelFormat;
    std::string codecName;
    ColorSpace colorSpace = ColorSpace::bt709Limited();
    int rotationDegrees = 0;
    InputColorProfile detectedColorProfile = InputColorProfile::Rec709;

    [[nodiscard]] friend bool operator==(const VideoStreamInfo&,
                                         const VideoStreamInfo&) noexcept = default;
};

struct AudioStreamInfo {
    std::uint32_t sampleRate = 48000;
    std::uint32_t channels = 2;
    std::string codecName;

    [[nodiscard]] friend bool operator==(const AudioStreamInfo&,
                                         const AudioStreamInfo&) noexcept = default;
};

struct ProxyInfo {
    std::filesystem::path proxyPath;
    ProxyStatus status = ProxyStatus::None;
    std::uint32_t width = 0;
    std::uint32_t height = 0;

    [[nodiscard]] friend bool operator==(const ProxyInfo&, const ProxyInfo&) noexcept = default;
};

// Beats found in (or tapped onto) an asset, in media time. Every clip of the asset shows them.
struct BeatGrid {
    static constexpr std::int64_t kSampleRate = 48000;
    static constexpr std::size_t kMaxBeats = 20000;

    double bpm = 0.0; // 0 when only tapped by hand
    std::vector<std::int64_t> beatSamples; // Sorted, unique, at `kSampleRate`

    [[nodiscard]] friend bool operator==(const BeatGrid&, const BeatGrid&) noexcept = default;
};

struct MediaAsset {
    AssetId id;
    std::string name;
    std::filesystem::path filePath;
    MediaKind kind = MediaKind::VideoAudio;
    RationalTime duration{0, Rational{1, 1}};
    std::optional<VideoStreamInfo> video;
    std::optional<AudioStreamInfo> audio;
    ProxyInfo proxy;
    std::optional<BeatGrid> beats;
    MediaFolderId folderId; // Folder of the media panel, empty at the top
    std::string licenseNote; // Where the media came from and the credit it needs
    // The part that the source monitor puts on the timeline. Missing: from the start, up to the end.
    std::optional<RationalTime> markIn;
    std::optional<RationalTime> markOut;
    std::optional<ImageEdit> imageEdit; // Set on pictures made from another picture of the project
    InputColorProfile inputColorProfile = InputColorProfile::Auto;

    [[nodiscard]] friend bool operator==(const MediaAsset&, const MediaAsset&) noexcept = default;
};

[[nodiscard]] inline InputColorProfile resolveAssetInputColorProfile(
    const MediaAsset& asset) noexcept {
    const InputColorProfile detected = asset.video.has_value()
                                           ? asset.video->detectedColorProfile
                                           : InputColorProfile::Rec709;
    return resolveAssetInputColorProfile(asset.inputColorProfile, detected);
}

} // namespace cutpro::core
