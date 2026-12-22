#pragma once

#include <cutpro/core/model/media_asset.h>
#include <cutpro/core/result.h>

#include <cstddef>
#include <filesystem>
#include <string>

namespace cutpro::media {

struct ProbeOptions {
    // Maximum number of video packets inspected to detect VFR PTS delta variation.
    std::size_t maxVfrSamplePackets = 90;
};

struct ProbedMediaInfo {
    core::MediaAsset asset;
    std::string containerFormat;
    int primaryVideoStreamIndex = -1;
    int primaryAudioStreamIndex = -1;
};

class MediaProber {
public:
    [[nodiscard]] static core::Result<ProbedMediaInfo> probeFile(
        const std::filesystem::path& filePath,
        const core::AssetId& assignedId = core::AssetId{},
        const ProbeOptions& options = {});
};

} // namespace cutpro::media
