#include <cutpro/media/ffmpeg_info.h>

#include <array>
#include <string_view>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/hwcontext.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace cutpro::media {

std::string ffmpegConfiguration() {
    const char* cfg = avcodec_configuration();
    return cfg != nullptr ? std::string(cfg) : std::string{};
}

std::string ffmpegLicense() {
    const char* lic = avcodec_license();
    return lic != nullptr ? std::string(lic) : std::string{};
}

std::string ffmpegVersion() {
    const char* ver = av_version_info();
    return ver != nullptr ? std::string(ver) : std::string{};
}

bool isFfmpegLgplCompliant() {
    const std::string cfg = ffmpegConfiguration();
    const std::string lic = ffmpegLicense();
    if (cfg.empty() || lic.empty()) {
        return false;
    }
    constexpr std::array<std::string_view, 8> kForbiddenFlags = {
        "--enable-gpl",
        "--enable-nonfree",
        "--enable-libx264",
        "--enable-libx265",
        "--enable-libfdk-aac",
        "--enable-frei0r",
        "--enable-libvidstab",
        "--enable-librubberband",
    };
    for (const std::string_view flag : kForbiddenFlags) {
        if (cfg.find(flag) != std::string::npos) {
            return false;
        }
    }
    return lic.find("LGPL") != std::string::npos;
}

FfmpegCapabilitySummary queryFfmpegCapabilities() {
    FfmpegCapabilitySummary summary;
    summary.version = ffmpegVersion();
    summary.license = ffmpegLicense();
    summary.configuration = ffmpegConfiguration();
    summary.avcodecVersion = avcodec_version();
    summary.avformatVersion = avformat_version();
    summary.avutilVersion = avutil_version();
    summary.swscaleVersion = swscale_version();
    summary.swresampleVersion = swresample_version();

    AVHWDeviceType hwType = AV_HWDEVICE_TYPE_NONE;
    while ((hwType = av_hwdevice_iterate_types(hwType)) != AV_HWDEVICE_TYPE_NONE) {
        if (const char* name = av_hwdevice_get_type_name(hwType); name != nullptr) {
            summary.hwDeviceTypes.emplace_back(name);
        }
    }

    constexpr std::array<const char*, 12> kDecodersToProbe = {
        "h264", "h264_qsv", "hevc", "hevc_qsv", "vp9", "av1", "av1_qsv",
        "mjpeg", "png", "aac", "mp3", "flac"
    };
    for (const char* name : kDecodersToProbe) {
        if (avcodec_find_decoder_by_name(name) != nullptr) {
            summary.availableDecoders.emplace_back(name);
        }
    }

    constexpr std::array<const char*, 14> kEncodersToProbe = {
        "h264_mf", "h264_qsv", "h264_amf", "libopenh264",
        "hevc_mf", "hevc_qsv", "hevc_amf",
        "av1_qsv", "av1_amf",
        "aac", "aac_mf", "flac", "pcm_s16le", "png"
    };
    for (const char* name : kEncodersToProbe) {
        if (avcodec_find_encoder_by_name(name) != nullptr) {
            summary.availableEncoders.emplace_back(name);
        }
    }

    return summary;
}

} // namespace cutpro::media
