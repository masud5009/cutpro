#pragma once

#include <cutpro/core/result.h>
#include <cutpro/export/presets/export_options.h>

#include <memory>
#include <string>
#include <vector>

struct AVCodec;
struct AVCodecContext;
struct AVCodecParameters;

namespace cutpro::export_engine {

struct ExportCodecCtxDeleter {
    void operator()(AVCodecContext* ctx) const noexcept;
};
using ExportCodecContextPtr = std::unique_ptr<AVCodecContext, ExportCodecCtxDeleter>;

struct SelectedVideoEncoder {
    ExportCodecContextPtr context;
    const AVCodec* codec = nullptr;
    std::string encoderName;
    int pixelFormat = 0; // AVPixelFormat
};

struct SelectedAudioEncoder {
    ExportCodecContextPtr context;
    const AVCodec* codec = nullptr;
    std::string encoderName;
    int sampleFormat = 0; // AVSampleFormat
    int frameSize = 1024;
};

// Selects and initializes strictly LGPL/OS-compliant video & audio encoders
// (NO x264, x265, fdk-aac, or GPL codecs).
// - H.264 priority: `h264_qsv` -> `h264_amf` -> `h264_mf`
// - HEVC  priority: `hevc_qsv` -> `hevc_amf` -> `hevc_mf`
// - AV1   priority: `av1_qsv` -> `av1_amf` -> `av1_mf`; ProRes: `prores_ks` on the processor
// - Audio priority: `aac` -> `aac_mf`, or `pcm_s16le` for WAV
class HwSwEncoderSelector {
public:
    [[nodiscard]] static std::vector<const char*> candidateVideoEncoderNames(
        VideoCodecPreference codecPref,
        HwEncoderPreference hwPref);

    [[nodiscard]] static core::Result<SelectedVideoEncoder> openVideoEncoder(
        const ExportSettings& settings,
        int outputFormatFlags);

    [[nodiscard]] static core::Result<SelectedAudioEncoder> openAudioEncoder(
        const ExportSettings& settings,
        int outputFormatFlags);

    // Copies `ExportSettings::colorSpace` into an output `AVCodecParameters` (`nclx` / VUI tags).
    static void applyColorSpaceToParameters(const core::ColorSpace& colorSpace,
                                            AVCodecParameters* codecpar) noexcept;

    // HEVC as `hvc1`, the only kind that Apple's players open.
    static void applyCodecTag(AVCodecParameters* codecpar) noexcept;
};

} // namespace cutpro::export_engine
