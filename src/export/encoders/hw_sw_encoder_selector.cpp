#include <cutpro/export/encoders/hw_sw_encoder_selector.h>

#include <cutpro/export/encoders/encoder_support.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <string_view>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libavutil/pixfmt.h>
#include <libavutil/samplefmt.h>
}

namespace cutpro::export_engine {

void ExportCodecCtxDeleter::operator()(AVCodecContext* ctx) const noexcept {
    if (ctx != nullptr) {
        avcodec_free_context(&ctx);
    }
}

namespace {

struct MappedAvColor {
    AVColorPrimaries primaries = AVCOL_PRI_BT709;
    AVColorTransferCharacteristic trc = AVCOL_TRC_BT709;
    AVColorSpace space = AVCOL_SPC_BT709;
    AVColorRange range = AVCOL_RANGE_MPEG;
};

[[nodiscard]] MappedAvColor toAvColor(const core::ColorSpace& cs) noexcept {
    MappedAvColor out;

    switch (cs.primaries) {
        case core::ColorPrimaries::BT601:
            out.primaries = AVCOL_PRI_SMPTE170M;
            break;
        case core::ColorPrimaries::BT2020:
            out.primaries = AVCOL_PRI_BT2020;
            break;
        case core::ColorPrimaries::BT709:
        default:
            out.primaries = AVCOL_PRI_BT709;
            break;
    }

    switch (cs.transfer) {
        case core::TransferCharacteristics::SRGB:
            out.trc = AVCOL_TRC_IEC61966_2_1;
            break;
        case core::TransferCharacteristics::PQ:
            out.trc = AVCOL_TRC_SMPTE2084;
            break;
        case core::TransferCharacteristics::HLG:
            out.trc = AVCOL_TRC_ARIB_STD_B67;
            break;
        case core::TransferCharacteristics::Linear:
            out.trc = AVCOL_TRC_LINEAR;
            break;
        case core::TransferCharacteristics::BT709:
        default:
            out.trc = AVCOL_TRC_BT709;
            break;
    }

    switch (cs.matrix) {
        case core::MatrixCoefficients::BT601:
            out.space = AVCOL_SPC_SMPTE170M;
            break;
        case core::MatrixCoefficients::BT2020NCL:
            out.space = AVCOL_SPC_BT2020_NCL;
            break;
        case core::MatrixCoefficients::IdentityRGB:
            out.space = AVCOL_SPC_RGB;
            break;
        case core::MatrixCoefficients::BT709:
        default:
            out.space = AVCOL_SPC_BT709;
            break;
    }

    out.range = (cs.range == core::ColorRange::Full) ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    return out;
}

[[nodiscard]] bool videoEncoderSupportsPixFmt(const AVCodec* codec,
                                              AVPixelFormat targetFmt) noexcept {
    const void* rawFmts = nullptr;
    int numFmts = 0;
    if (avcodec_get_supported_config(
            nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &rawFmts, &numFmts) < 0 ||
        rawFmts == nullptr || numFmts <= 0) {
        return true;
    }
    const auto* fmts = static_cast<const AVPixelFormat*>(rawFmts);
    for (int i = 0; i < numFmts; ++i) {
        if (fmts[i] == targetFmt) {
            return true;
        }
    }
    return false;
}

// Each vendor names its settings differently. Unknown names are left out by FFmpeg.
void applyEncoderOptions(AVCodecContext* ctx, std::string_view name) {
    const auto set = [ctx](const char* key, const char* value) { (void)av_opt_set(ctx->priv_data, key, value, 0); };
    if (name.ends_with("_amf")) {
        set("usage", "transcoding");
        set("quality", "quality");
        set("rc", "vbr_peak");
    } else if (name.ends_with("_mf")) {
        // With its variable rates the encoder of Windows uses a fraction of the bits for the first seconds
        set("rate_control", "cbr");
    }
}

} // namespace

std::vector<const char*> HwSwEncoderSelector::candidateVideoEncoderNames(
    VideoCodecPreference codecPref,
    HwEncoderPreference hwPref) {
    if (codecPref == VideoCodecPreference::None) {
        return {};
    }

    if (codecPref == VideoCodecPreference::ProRes) {
        return {"prores_ks"}; // On the processor
    }

    std::array<const char*, 3> names{"h264_qsv", "h264_amf", "h264_mf"};
    if (codecPref == VideoCodecPreference::Hevc) {
        names = {"hevc_qsv", "hevc_amf", "hevc_mf"};
    } else if (codecPref == VideoCodecPreference::Av1) {
        names = {"av1_qsv", "av1_amf", "av1_mf"};
    }
    switch (hwPref) {
        case HwEncoderPreference::ForceQSV:
            return {names[0]};
        case HwEncoderPreference::ForceAMF:
            return {names[1]};
        case HwEncoderPreference::ForceMF:
            return {names[2]};
        case HwEncoderPreference::Auto:
        default:
            return {names.begin(), names.end()};
    }
}

void HwSwEncoderSelector::applyColorSpaceToParameters(const core::ColorSpace& colorSpace,
                                                      AVCodecParameters* codecpar) noexcept {
    if (codecpar == nullptr) {
        return;
    }
    const MappedAvColor mapped = toAvColor(colorSpace);
    codecpar->color_primaries = mapped.primaries;
    codecpar->color_trc = mapped.trc;
    codecpar->color_space = mapped.space;
    codecpar->color_range = mapped.range;
}

void HwSwEncoderSelector::applyCodecTag(AVCodecParameters* codecpar) noexcept {
    if (codecpar != nullptr && codecpar->codec_id == AV_CODEC_ID_HEVC) {
        codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');
    }
}

core::Result<SelectedVideoEncoder> HwSwEncoderSelector::openVideoEncoder(
    const ExportSettings& settings,
    int outputFormatFlags) {
    if (!settings.hasVideo()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Video encoding is not enabled");
    }

    const int evenW = static_cast<int>(std::max<std::uint32_t>(2U, settings.width & ~1U));
    const int evenH = static_cast<int>(std::max<std::uint32_t>(2U, settings.height & ~1U));
    if (settings.frameRate.num <= 0 || settings.frameRate.den <= 0) {
        return core::Err(core::ErrorCode::InvalidArgument, "Invalid export frameRate");
    }

    static std::mutex sStickyMutex;
    static std::array<std::string, 5> sLastAuto; // By codec
    std::string& remembered = sLastAuto[static_cast<std::size_t>(settings.videoCodec)];

    std::vector<const char*> candidates =
        candidateVideoEncoderNames(settings.videoCodec, settings.hwPreference);
    if (settings.hwPreference == HwEncoderPreference::Auto) {
        std::scoped_lock lock(sStickyMutex);
        const std::string& sticky = remembered;
        if (!sticky.empty()) {
            const auto it = std::find_if(candidates.begin(), candidates.end(), [&](const char* n) {
                return sticky == n;
            });
            if (it != candidates.end() && it != candidates.begin()) {
                const char* hit = *it;
                candidates.erase(it);
                candidates.insert(candidates.begin(), hit);
            }
        }
    }

    const MappedAvColor avCol = toAvColor(settings.colorSpace);
    const AVRational encFps{static_cast<int>(settings.frameRate.num),
                            static_cast<int>(settings.frameRate.den)};
    const AVRational encTb{static_cast<int>(settings.frameRate.den),
                           static_cast<int>(settings.frameRate.num)};

    const bool proRes = settings.videoCodec == VideoCodecPreference::ProRes;
    const std::vector<AVPixelFormat> pixCandidates =
        proRes ? std::vector{AV_PIX_FMT_YUV422P10LE} : std::vector{AV_PIX_FMT_NV12, AV_PIX_FMT_YUV420P};
    for (const char* encName : candidates) {
        const AVCodec* codec = avcodec_find_encoder_by_name(encName);
        if (codec == nullptr) {
            continue;
        }
        for (const AVPixelFormat pixFmt : pixCandidates) {
            if (!videoEncoderSupportsPixFmt(codec, pixFmt)) {
                continue;
            }
            for (int attempt = 0; attempt < 2; ++attempt) {
                ExportCodecContextPtr ctx(avcodec_alloc_context3(codec));
                if (!ctx) {
                    continue;
                }
                ctx->width = evenW;
                ctx->height = evenH;
                ctx->time_base = encTb;
                ctx->framerate = encFps;
                ctx->bit_rate = static_cast<std::int64_t>(settings.videoBitrateBps);
                ctx->gop_size = static_cast<int>(std::max<std::uint32_t>(1U, settings.gopSize));
                if (attempt == 0) {
                    ctx->max_b_frames = 0;
                    if (!proRes) {
                        ctx->rc_max_rate = ctx->bit_rate + ctx->bit_rate / 2;
                        ctx->rc_buffer_size = static_cast<int>(std::min<std::int64_t>(ctx->bit_rate * 2, 2'000'000'000LL));
                        applyEncoderOptions(ctx.get(), encName);
                    }
                }
                if (proRes) {
                    ctx->bit_rate = 0; // The profile decides
                    ctx->gop_size = 1;
                    ctx->thread_count = 0;
                    (void)av_opt_set_int(ctx->priv_data, "profile", static_cast<int>(settings.proResProfile), 0);
                }
                ctx->pix_fmt = pixFmt;
                ctx->color_primaries = avCol.primaries;
                ctx->color_trc = avCol.trc;
                ctx->colorspace = avCol.space;
                ctx->color_range = avCol.range;

                if ((outputFormatFlags & AVFMT_GLOBALHEADER) != 0) {
                    ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
                }

                if (avcodec_open2(ctx.get(), codec, nullptr) == 0) {
                    if (settings.hwPreference == HwEncoderPreference::Auto) {
                        std::scoped_lock lock(sStickyMutex);
                        remembered = codec->name;
                    }
                    SelectedVideoEncoder out;
                    out.context = std::move(ctx);
                    out.codec = codec;
                    out.encoderName = codec->name;
                    out.pixelFormat = static_cast<int>(pixFmt);
                    return out;
                }
            }
        }
    }

    std::vector<VideoCodecPreference> alternatives;
    constexpr std::array<VideoCodecPreference, 4> kProbeOrder{
        VideoCodecPreference::H264,
        VideoCodecPreference::Hevc,
        VideoCodecPreference::ProRes,
        VideoCodecPreference::Av1,
    };
    for (const VideoCodecPreference alt : kProbeOrder) {
        if (alt == settings.videoCodec) {
            continue;
        }
        const auto altNames = candidateVideoEncoderNames(alt, HwEncoderPreference::Auto);
        bool found = false;
        for (const char* altEncName : altNames) {
            const AVCodec* altCodec = avcodec_find_encoder_by_name(altEncName);
            if (altCodec == nullptr) {
                continue;
            }
            ExportCodecContextPtr altCtx(avcodec_alloc_context3(altCodec));
            if (!altCtx) {
                continue;
            }
            altCtx->width = evenW;
            altCtx->height = evenH;
            altCtx->time_base = encTb;
            altCtx->framerate = encFps;
            altCtx->pix_fmt = (alt == VideoCodecPreference::ProRes)
                                  ? AV_PIX_FMT_YUV422P10LE
                                  : AV_PIX_FMT_NV12;
            if (!videoEncoderSupportsPixFmt(altCodec, altCtx->pix_fmt)) {
                altCtx->pix_fmt = AV_PIX_FMT_YUV420P;
            }
            if (alt == VideoCodecPreference::ProRes) {
                altCtx->bit_rate = 0;
                altCtx->gop_size = 1;
                (void)av_opt_set_int(altCtx->priv_data, "profile", static_cast<int>(ProResProfile::Standard), 0);
            } else {
                altCtx->bit_rate = static_cast<int64_t>(std::max<std::uint64_t>(250'000ULL, settings.videoBitrateBps));
            }
            if (avcodec_open2(altCtx.get(), altCodec, nullptr) == 0) {
                found = true;
                break;
            }
        }
        if (found) {
            alternatives.push_back(alt);
        }
    }

    const UnsupportedEncoderAdvice advice = adviseUnsupportedEncoder(
        settings.videoCodec,
        settings.container,
        PictureSize{static_cast<std::uint32_t>(evenW), static_cast<std::uint32_t>(evenH)},
        settings.frameRate,
        alternatives);
    return core::Err(core::ErrorCode::NotFound, advice.message);
}

core::Result<SelectedAudioEncoder> HwSwEncoderSelector::openAudioEncoder(
    const ExportSettings& settings,
    int outputFormatFlags) {
    if (!settings.hasAudio()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Audio encoding is not enabled");
    }

    const int outRate = static_cast<int>(std::max<std::uint32_t>(8000U, settings.sampleRate));

    if (settings.container == ExportContainer::Wav ||
        settings.audioCodec == AudioCodecPreference::PcmS16Le) {
        const AVCodec* pcmCodec = avcodec_find_encoder(AV_CODEC_ID_PCM_S16LE);
        if (pcmCodec == nullptr) {
            return core::Err(core::ErrorCode::NotFound, "pcm_s16le encoder unavailable");
        }
        ExportCodecContextPtr ctx(avcodec_alloc_context3(pcmCodec));
        if (!ctx) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to allocate PCM codec context");
        }
        av_channel_layout_default(&ctx->ch_layout, 2);
        ctx->sample_rate = outRate;
        ctx->sample_fmt = AV_SAMPLE_FMT_S16;
        ctx->time_base = AVRational{1, outRate};
        if (avcodec_open2(ctx.get(), pcmCodec, nullptr) < 0) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to open pcm_s16le encoder");
        }

        SelectedAudioEncoder out;
        out.context = std::move(ctx);
        out.codec = pcmCodec;
        out.encoderName = pcmCodec->name;
        out.sampleFormat = static_cast<int>(AV_SAMPLE_FMT_S16);
        out.frameSize = 1024;
        return out;
    }

    const char* aacCandidates[] = {"aac", "aac_mf"};
    for (const char* name : aacCandidates) {
        const AVCodec* cand = avcodec_find_encoder_by_name(name);
        if (cand == nullptr) {
            continue;
        }

        const void* rawFmts = nullptr;
        int numFmts = 0;
        AVSampleFormat chosenFmt = AV_SAMPLE_FMT_FLTP;
        if (avcodec_get_supported_config(
                nullptr, cand, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &rawFmts, &numFmts) >= 0 &&
            rawFmts != nullptr && numFmts > 0) {
            chosenFmt = static_cast<const AVSampleFormat*>(rawFmts)[0];
        } else if (std::strcmp(name, "aac_mf") == 0) {
            chosenFmt = AV_SAMPLE_FMT_S16;
        }

        ExportCodecContextPtr ctx(avcodec_alloc_context3(cand));
        if (!ctx) {
            continue;
        }
        av_channel_layout_default(&ctx->ch_layout, 2);
        ctx->sample_rate = outRate;
        ctx->sample_fmt = chosenFmt;
        ctx->bit_rate = static_cast<std::int64_t>(settings.audioBitrateBps);
        ctx->time_base = AVRational{1, outRate};
        if ((outputFormatFlags & AVFMT_GLOBALHEADER) != 0) {
            ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }

        if (avcodec_open2(ctx.get(), cand, nullptr) == 0) {
            const int resolvedFrameSize = (ctx->frame_size > 0) ? ctx->frame_size : 1024;
            SelectedAudioEncoder out;
            out.context = std::move(ctx);
            out.codec = cand;
            out.encoderName = cand->name;
            out.sampleFormat = static_cast<int>(chosenFmt);
            out.frameSize = resolvedFrameSize;
            return out;
        }
    }

    return core::Err(core::ErrorCode::NotFound,
                     "No compatible LGPL/OS AAC audio encoder available");
}

} // namespace cutpro::export_engine
