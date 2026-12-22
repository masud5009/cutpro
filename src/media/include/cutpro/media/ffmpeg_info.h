#pragma once

#include <string>
#include <vector>

namespace cutpro::media {

struct FfmpegCapabilitySummary {
    std::string version;
    std::string license;
    std::string configuration;
    std::vector<std::string> hwDeviceTypes;
    std::vector<std::string> availableDecoders;
    std::vector<std::string> availableEncoders;
    unsigned avcodecVersion = 0;
    unsigned avformatVersion = 0;
    unsigned avutilVersion = 0;
    unsigned swscaleVersion = 0;
    unsigned swresampleVersion = 0;
};

[[nodiscard]] std::string ffmpegConfiguration();
[[nodiscard]] std::string ffmpegLicense();
[[nodiscard]] std::string ffmpegVersion();
[[nodiscard]] bool isFfmpegLgplCompliant();
[[nodiscard]] FfmpegCapabilitySummary queryFfmpegCapabilities();

} // namespace cutpro::media
