#include <cutpro/export/pipeline/video_upscaler.h>

#include <cutpro/ai/imaging/image_pipeline.h>
#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/core/math/color_space.h>
#include <cutpro/export/encoders/hw_sw_encoder_selector.h>
#include <cutpro/render/passes/video_upscaler_gpu.h>

#include "mux_util.h"

extern "C" {
#include <libavutil/display.h>
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::export_engine {

namespace fs = std::filesystem;

namespace {

struct FormatInDeleter {
    void operator()(AVFormatContext* ctx) const noexcept { avformat_close_input(&ctx); }
};
using FormatInputPtr = std::unique_ptr<AVFormatContext, FormatInDeleter>;

struct CodecCtxDeleter {
    void operator()(AVCodecContext* ctx) const noexcept { avcodec_free_context(&ctx); }
};
using CodecCtxPtr = std::unique_ptr<AVCodecContext, CodecCtxDeleter>;

constexpr std::uint32_t kMax4KLong = 3840U;
constexpr std::uint32_t kMax4KShort = 2160U;

[[nodiscard]] bool sameFile(const fs::path& a, const fs::path& b) noexcept {
    std::error_code ec;
    return a == b || (fs::exists(b, ec) && fs::equivalent(a, b, ec));
}

[[nodiscard]] std::uint32_t toEvenAtLeast2(double v) noexcept {
    const auto r = static_cast<std::int64_t>(std::llround(v));
    const std::int64_t even = (r + 1) & ~std::int64_t{1};
    return static_cast<std::uint32_t>(std::max<std::int64_t>(2, even));
}

[[nodiscard]] int swsColorspace(AVColorSpace cs) noexcept {
    switch (cs) {
        case AVCOL_SPC_BT470BG:
        case AVCOL_SPC_SMPTE170M:
            return SWS_CS_ITU601;
        case AVCOL_SPC_BT2020_NCL:
        case AVCOL_SPC_BT2020_CL:
            return SWS_CS_BT2020;
        case AVCOL_SPC_BT709:
        default:
            return SWS_CS_ITU709;
    }
}

[[nodiscard]] bool isMp4CopyableAudio(AVCodecID id) noexcept {
    return id == AV_CODEC_ID_AAC || id == AV_CODEC_ID_MP3 ||
           id == AV_CODEC_ID_AC3 || id == AV_CODEC_ID_ALAC;
}

void copyStreamColorParams(const AVCodecParameters* src, AVCodecContext* dstEnc) noexcept {
    dstEnc->color_primaries = src->color_primaries;
    dstEnc->color_trc = src->color_trc;
    dstEnc->colorspace = src->color_space;
    dstEnc->color_range = src->color_range;
    if (src->sample_aspect_ratio.num > 0 && src->sample_aspect_ratio.den > 0) {
        dstEnc->sample_aspect_ratio = src->sample_aspect_ratio;
    }
}

void copyDisplayMatrixSideData(const AVStream* inStream, AVStream* outStream) noexcept {
    const AVPacketSideData* sd = av_packet_side_data_get(
        inStream->codecpar->coded_side_data,
        inStream->codecpar->nb_coded_side_data,
        AV_PKT_DATA_DISPLAYMATRIX);
    if (sd != nullptr && sd->size >= static_cast<std::size_t>(9 * sizeof(std::int32_t))) {
        AVPacketSideData* dst = av_packet_side_data_new(
            &outStream->codecpar->coded_side_data,
            &outStream->codecpar->nb_coded_side_data,
            AV_PKT_DATA_DISPLAYMATRIX,
            sd->size,
            0);
        if (dst != nullptr && dst->data != nullptr) {
            std::memcpy(dst->data, sd->data, sd->size);
        }
    }
}

[[nodiscard]] std::uint64_t pickTargetBitrateBps(std::uint32_t w, std::uint32_t h, double fps) noexcept {
    const double pxPerSec = static_cast<double>(w) * static_cast<double>(h) * std::clamp(fps, 15.0, 120.0);
    // ~0.16 bits per pixel-second (clean crisp quality without huge files on 8 GB PCs)
    const double bps = std::clamp(pxPerSec * 0.16, 4'000'000.0, 48'000'000.0);
    return static_cast<std::uint64_t>(bps);
}

[[nodiscard]] bool waitWhilePausedOrPlaying(const UpscaleRequest& req,
                                            std::stop_token stop,
                                            bool& outPaused,
                                            bool& outPlaying) {
    outPaused = false;
    outPlaying = false;
    while (req.pauseFlag != nullptr && req.pauseFlag->load(std::memory_order_acquire)) {
        if (stop.stop_requested()) return false;
        outPaused = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
    if (req.playbackActive != nullptr && req.playbackActive->load(std::memory_order_acquire)) {
        outPlaying = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    return !stop.stop_requested();
}

} // namespace

UpscaleTargetSize computeUpscaleTargetSize(std::uint32_t srcW,
                                           std::uint32_t srcH,
                                           int scaleFactor) noexcept {
    UpscaleTargetSize out;
    if (srcW == 0 || srcH == 0) {
        return out;
    }
    const double mult = (scaleFactor >= 4) ? 4.0 : 2.0;
    double w = static_cast<double>(srcW) * mult;
    double h = static_cast<double>(srcH) * mult;

    const bool portrait = (srcH > srcW);
    const double maxW = static_cast<double>(portrait ? kMax4KShort : kMax4KLong);
    const double maxH = static_cast<double>(portrait ? kMax4KLong : kMax4KShort);

    if (w > maxW || h > maxH) {
        const double fit = std::min(maxW / w, maxH / h);
        w *= fit;
        h *= fit;
        out.cappedAt4K = true;
    }
    out.width = toEvenAtLeast2(w);
    out.height = toEvenAtLeast2(h);
    return out;
}

std::uint64_t estimateUpscaleRequiredBytes(std::uint64_t inputFileBytes,
                                           std::uint32_t srcW,
                                           std::uint32_t srcH,
                                           std::uint32_t dstW,
                                           std::uint32_t dstH,
                                           double durationSec,
                                           bool previewOnly) noexcept {
    const double inPx = std::max(1.0, static_cast<double>(srcW) * srcH);
    const double outPx = std::max(1.0, static_cast<double>(dstW) * dstH);
    const double areaRatio = std::max(1.0, outPx / inPx);
    const double durScale =
        previewOnly ? std::clamp(3.0 / std::max(0.5, durationSec), 0.02, 1.0) : 1.0;

    const auto byRatio = static_cast<std::uint64_t>(
        static_cast<double>(inputFileBytes) * areaRatio * 1.45 * durScale);
    const auto byBitrate = static_cast<std::uint64_t>(
        (pickTargetBitrateBps(dstW, dstH, 30.0) / 8.0) * std::max(0.5, durationSec) * durScale * 1.25);
    constexpr std::uint64_t kHeadroom = 64ULL * 1024ULL * 1024ULL;
    return std::max(byRatio, byBitrate) + kHeadroom;
}

core::Result<UpscaleResult> upscaleVideoFile(
    const UpscaleRequest& request,
    const std::function<void(const UpscaleProgress&)>& onProgress,
    std::stop_token stop) {
    if (request.inputPath.empty() || request.outputPath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Input and output paths are required");
    }
    if (sameFile(request.inputPath, request.outputPath)) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Choose a different output file name so the original stays unchanged");
    }

    // Validate High-quality model availability up front (never download!)
    if (request.quality == UpscaleQuality::High) {
        std::error_code ec;
        if (request.modelPath.empty() || !fs::is_regular_file(request.modelPath, ec)) {
            return core::Err(
                core::ErrorCode::NotFound,
                "Real-ESRGAN model is missing. Place a BSD-3-Clause Real-ESRGAN .onnx file "
                "(name containing 'esrgan') into the CutPro models/images folder.");
        }
    }

    AVFormatContext* rawIn = nullptr;
    if (const int rc = avformat_open_input(&rawIn, toUtf8Path(request.inputPath).c_str(), nullptr, nullptr);
        rc < 0) {
        return core::Err(core::ErrorCode::IoError, "Could not open input video: " + avErrorStr(rc));
    }
    FormatInputPtr inFmt(rawIn);
    if (const int rc = avformat_find_stream_info(inFmt.get(), nullptr); rc < 0) {
        return core::Err(core::ErrorCode::ParseError, "Could not read input streams: " + avErrorStr(rc));
    }

    const int inVideoIdx = av_find_best_stream(inFmt.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (inVideoIdx < 0) {
        return core::Err(core::ErrorCode::InvalidArgument, "Input file has no video stream");
    }
    const int inAudioIdx = av_find_best_stream(inFmt.get(), AVMEDIA_TYPE_AUDIO, -1, inVideoIdx, nullptr, 0);

    const AVStream* inVideo = inFmt->streams[inVideoIdx];
    const std::uint32_t srcW = static_cast<std::uint32_t>(std::max(0, inVideo->codecpar->width));
    const std::uint32_t srcH = static_cast<std::uint32_t>(std::max(0, inVideo->codecpar->height));
    if (srcW < 2 || srcH < 2) {
        return core::Err(core::ErrorCode::InvalidArgument, "Input video has invalid dimensions");
    }

    const UpscaleTargetSize target = computeUpscaleTargetSize(srcW, srcH, request.scaleFactor);
    const double totalDurationSec = (inFmt->duration > 0)
                                        ? (static_cast<double>(inFmt->duration) / static_cast<double>(AV_TIME_BASE))
                                        : ((inVideo->duration > 0)
                                               ? static_cast<double>(inVideo->duration) * av_q2d(inVideo->time_base)
                                               : 0.0);

    std::error_code fsEc;
    const std::uint64_t inFileBytes = fs::is_regular_file(request.inputPath, fsEc)
                                          ? fs::file_size(request.inputPath, fsEc)
                                          : 0ULL;
    const std::uint64_t requiredBytes = estimateUpscaleRequiredBytes(
        inFileBytes, srcW, srcH, target.width, target.height, totalDurationSec, request.previewOnly);

    const fs::path parentDir = request.outputPath.has_parent_path()
                                   ? request.outputPath.parent_path()
                                   : fs::current_path(fsEc);
    fs::create_directories(parentDir, fsEc);

    std::uint64_t availBytes = UINT64_MAX;
    if (request.queryAvailableBytes) {
        availBytes = request.queryAvailableBytes(parentDir);
    } else {
        const auto sp = fs::space(parentDir, fsEc);
        if (!fsEc) {
            availBytes = sp.available;
        }
    }
    if (availBytes < requiredBytes) {
        const double needMb = static_cast<double>(requiredBytes) / (1024.0 * 1024.0);
        const double haveMb = static_cast<double>(availBytes) / (1024.0 * 1024.0);
        return core::Err(
            core::ErrorCode::IoError,
            "Not enough free disk space. Need about " + std::to_string(static_cast<int>(std::ceil(needMb))) +
                " MB, available " + std::to_string(static_cast<int>(std::floor(haveMb))) + " MB.");
    }

    // Open video decoder
    const AVCodec* decCodec = avcodec_find_decoder(inVideo->codecpar->codec_id);
    if (decCodec == nullptr) {
        return core::Err(core::ErrorCode::NotFound, "No decoder available for input video codec");
    }
    CodecCtxPtr vDec(avcodec_alloc_context3(decCodec));
    if (!vDec || avcodec_parameters_to_context(vDec.get(), inVideo->codecpar) < 0) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to configure video decoder");
    }
    vDec->thread_count = 0;
    if (const int rc = avcodec_open2(vDec.get(), decCodec, nullptr); rc < 0) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to open video decoder: " + avErrorStr(rc));
    }

    // Determine nominal frame rate for encoder configuration (actual frame times stay VFR!)
    AVRational nomRate = (inVideo->avg_frame_rate.num > 0 && inVideo->avg_frame_rate.den > 0)
                             ? inVideo->avg_frame_rate
                             : ((inVideo->r_frame_rate.num > 0 && inVideo->r_frame_rate.den > 0)
                                    ? inVideo->r_frame_rate
                                    : AVRational{30, 1});
    double fpsDouble = av_q2d(nomRate);
    if (!(fpsDouble >= 1.0 && fpsDouble <= 240.0)) {
        nomRate = AVRational{30, 1};
        fpsDouble = 30.0;
    }

    // Prepare output muxer writing strictly to a unique sibling temp file
    const fs::path tempPath = makeTempSiblingPath(request.outputPath);
    TempFileGuard tempGuard(tempPath);
    const std::string tempUrl = toUtf8Path(tempPath);

    AVFormatContext* rawOut = nullptr;
    if (avformat_alloc_output_context2(&rawOut, nullptr, "mp4", tempUrl.c_str()) < 0 || rawOut == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "Could not create MP4 output writer");
    }
    FormatOutputPtr outFmt(rawOut);

    // Open video encoder (LGPL / OS HW/SW selector)
    ExportSettings vSettings;
    vSettings.outputPath = tempPath;
    vSettings.container = ExportContainer::Mp4;
    vSettings.videoCodec = VideoCodecPreference::H264;
    vSettings.hwPreference = request.hwPreference;
    vSettings.width = target.width;
    vSettings.height = target.height;
    vSettings.frameRate = core::Rational{nomRate.num, nomRate.den};
    vSettings.videoBitrateBps = pickTargetBitrateBps(target.width, target.height, fpsDouble);
    vSettings.includeAudio = false;

    auto encRes = HwSwEncoderSelector::openVideoEncoder(vSettings, outFmt->oformat->flags);
    if (!encRes) {
        return core::Err(encRes.error().code, encRes.error().message);
    }
    SelectedVideoEncoder vEnc = std::move(encRes.value());
    // Use fine VFR-capable time base so variable frame timestamps survive without drift
    vEnc.context->time_base = AVRational{1, 90000};
    copyStreamColorParams(inVideo->codecpar, vEnc.context.get());

    AVStream* outVideo = avformat_new_stream(outFmt.get(), nullptr);
    if (outVideo == nullptr || avcodec_parameters_from_context(outVideo->codecpar, vEnc.context.get()) < 0) {
        return core::Err(core::ErrorCode::InvalidState, "Could not create output video stream");
    }
    outVideo->time_base = AVRational{1, 90000};
    outVideo->avg_frame_rate = nomRate;
    outVideo->codecpar->color_primaries = inVideo->codecpar->color_primaries;
    outVideo->codecpar->color_trc = inVideo->codecpar->color_trc;
    outVideo->codecpar->color_space = inVideo->codecpar->color_space;
    outVideo->codecpar->color_range = inVideo->codecpar->color_range;
    copyDisplayMatrixSideData(inVideo, outVideo);
    HwSwEncoderSelector::applyCodecTag(outVideo->codecpar);

    // Prepare audio stream (stream copy when MP4-compatible, AAC fallback otherwise)
    AVStream* outAudio = nullptr;
    bool copyAudio = false;
    CodecCtxPtr aDec;
    std::optional<SelectedAudioEncoder> aEnc;
    SwrContextPtr swr;
    AudioFifoPtr aFifo;
    std::int64_t nextAudioPts = 0;

    if (inAudioIdx >= 0) {
        const AVStream* inAudio = inFmt->streams[inAudioIdx];
        if (isMp4CopyableAudio(inAudio->codecpar->codec_id)) {
            outAudio = avformat_new_stream(outFmt.get(), nullptr);
            if (outAudio == nullptr || avcodec_parameters_copy(outAudio->codecpar, inAudio->codecpar) < 0) {
                return core::Err(core::ErrorCode::InvalidState, "Could not copy audio stream parameters");
            }
            outAudio->codecpar->codec_tag = 0;
            outAudio->time_base = inAudio->time_base;
            copyAudio = true;
        } else {
            const AVCodec* ad = avcodec_find_decoder(inAudio->codecpar->codec_id);
            if (ad != nullptr) {
                aDec.reset(avcodec_alloc_context3(ad));
                if (aDec && avcodec_parameters_to_context(aDec.get(), inAudio->codecpar) >= 0 &&
                    avcodec_open2(aDec.get(), ad, nullptr) >= 0) {
                    ExportSettings aSet;
                    aSet.container = ExportContainer::Mp4;
                    aSet.includeAudio = true;
                    aSet.sampleRate = 48000;
                    aSet.audioBitrateBps = 192000;
                    auto aOpen = HwSwEncoderSelector::openAudioEncoder(aSet, outFmt->oformat->flags);
                    if (aOpen) {
                        aEnc = std::move(aOpen.value());
                        outAudio = avformat_new_stream(outFmt.get(), nullptr);
                        if (outAudio != nullptr &&
                            avcodec_parameters_from_context(outAudio->codecpar, aEnc->context.get()) >= 0) {
                            outAudio->time_base = aEnc->context->time_base;
                            SwrContext* rawSwr = nullptr;
                            AVChannelLayout inLay = aDec->ch_layout;
                            if (inLay.nb_channels == 0) {
                                av_channel_layout_default(&inLay, 2);
                            }
                            if (swr_alloc_set_opts2(
                                    &rawSwr,
                                    &aEnc->context->ch_layout,
                                    static_cast<AVSampleFormat>(aEnc->sampleFormat),
                                    aEnc->context->sample_rate,
                                    &inLay,
                                    aDec->sample_fmt,
                                    aDec->sample_rate,
                                    0,
                                    nullptr) >= 0 &&
                                swr_init(rawSwr) >= 0) {
                                swr.reset(rawSwr);
                                aFifo.reset(av_audio_fifo_alloc(
                                    static_cast<AVSampleFormat>(aEnc->sampleFormat),
                                    aEnc->context->ch_layout.nb_channels,
                                    4096));
                            }
                        }
                    }
                }
            }
        }
    }

    if ((outFmt->oformat->flags & AVFMT_NOFILE) == 0) {
        if (const int rc = avio_open(&outFmt->pb, tempUrl.c_str(), AVIO_FLAG_WRITE); rc < 0) {
            return core::Err(core::ErrorCode::IoError, "Could not open output file for writing: " + avErrorStr(rc));
        }
    }
    AvDictGuard muxOpts;
    (void)av_dict_set(&muxOpts.dict, "movflags", "+faststart", 0);
    if (const int rc = avformat_write_header(outFmt.get(), &muxOpts.dict); rc < 0) {
        return core::Err(core::ErrorCode::InvalidState, "Could not write output header: " + avErrorStr(rc));
    }

    // Optional preview seek
    const double previewStart = request.previewOnly ? std::max(0.0, request.previewStartSeconds) : 0.0;
    const double previewEnd = request.previewOnly ? (previewStart + std::max(0.4, request.previewSeconds)) : 1e18;
    if (previewStart > 0.05) {
        const auto seekTs = static_cast<std::int64_t>(previewStart * AV_TIME_BASE);
        (void)av_seek_frame(inFmt.get(), -1, seekTs, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(vDec.get());
        if (aDec) avcodec_flush_buffers(aDec.get());
    }

    // Upscaler backends (scoped strictly to this function so all GPU/AI memory frees on return!)
    render::VideoUpscalerGpu gpuUpscaler;
    ai::EphemeralModelManager modelManager;
    std::unique_ptr<ai::VideoUpscaleModelRunner> esrganRunner;
    if (request.quality == UpscaleQuality::High) {
        ai::TiledUpscaleModelOptions opts;
        opts.preferredTileSize = 192;
        opts.overlapBorder = 12;
        opts.simulateDmlFailure = request.simulateDmlFailureForTest;
        esrganRunner = std::make_unique<ai::VideoUpscaleModelRunner>(
            request.modelPath, modelManager, opts);
    }

    const int srcRangeFull = (inVideo->codecpar->color_range == AVCOL_RANGE_JPEG) ? 1 : 0;
    const int dstRangeFull = (vEnc.context->color_range == AVCOL_RANGE_JPEG) ? 1 : 0;
    const int csMatrix = swsColorspace(inVideo->codecpar->color_space);

    SwsContextPtr toRgba;
    SwsContextPtr fromRgba;
    const auto outEncPixFmt = static_cast<AVPixelFormat>(vEnc.pixelFormat);
    std::vector<std::uint8_t> srcRgba(static_cast<std::size_t>(srcW) * srcH * 4U);
    std::vector<std::uint8_t> dstRgba(static_cast<std::size_t>(target.width) * target.height * 4U);

    FramePtr decFrame(av_frame_alloc());
    FramePtr encFrame(av_frame_alloc());
    encFrame->format = outEncPixFmt;
    encFrame->width = static_cast<int>(target.width);
    encFrame->height = static_cast<int>(target.height);
    if (av_frame_get_buffer(encFrame.get(), 32) < 0) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to allocate output video frame");
    }

    PacketPtr inPkt(av_packet_alloc());
    PacketPtr outPkt(av_packet_alloc());

    UpscaleResult result;
    result.srcWidth = srcW;
    result.srcHeight = srcH;
    result.dstWidth = target.width;
    result.dstHeight = target.height;
    result.cappedAt4K = target.cappedAt4K;
    result.videoEncoderName = vEnc.encoderName;

    const std::uint64_t totalEstFrames = std::max<std::uint64_t>(
        1,
        static_cast<std::uint64_t>(std::llround(
            (request.previewOnly ? std::min(totalDurationSec, request.previewSeconds) : totalDurationSec) * fpsDouble)));

    const auto tStart = std::chrono::steady_clock::now();
    std::int64_t lastOutVideoPts = -1;
    bool hitPreviewEnd = false;
    bool usedGpuFallbackToCpu = false;
    int firstTileUsed = 0;
    std::string backendLabel = (request.quality == UpscaleQuality::High) ? "Real-ESRGAN" : "GPU (Standard)";

    auto flushVideoEncoder = [&]() -> core::Result<void> {
        for (;;) {
            const int rc = avcodec_receive_packet(vEnc.context.get(), outPkt.get());
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) break;
            if (rc < 0) return core::Err(core::ErrorCode::InvalidState, "Video encode failed: " + avErrorStr(rc));
            av_packet_rescale_ts(outPkt.get(), vEnc.context->time_base, outVideo->time_base);
            outPkt->stream_index = outVideo->index;
            if (const int w = av_interleaved_write_frame(outFmt.get(), outPkt.get()); w < 0) {
                return core::Err(core::ErrorCode::IoError, "Mux failed: " + avErrorStr(w));
            }
        }
        return core::Result<void>::ok();
    };

    auto encodeAudioFifo = [&](bool flush) -> core::Result<void> {
        if (!aEnc || !aFifo || outAudio == nullptr) return core::Result<void>::ok();
        const int frameSz = std::max(1, aEnc->frameSize);
        while (av_audio_fifo_size(aFifo.get()) >= frameSz || (flush && av_audio_fifo_size(aFifo.get()) > 0)) {
            const int n = std::min(av_audio_fifo_size(aFifo.get()), frameSz);
            FramePtr af(av_frame_alloc());
            af->nb_samples = n;
            af->format = aEnc->sampleFormat;
            af->sample_rate = aEnc->context->sample_rate;
            av_channel_layout_copy(&af->ch_layout, &aEnc->context->ch_layout);
            if (av_frame_get_buffer(af.get(), 0) < 0) break;
            av_audio_fifo_read(aFifo.get(), reinterpret_cast<void**>(af->data), n);
            af->pts = nextAudioPts;
            nextAudioPts += n;
            if (avcodec_send_frame(aEnc->context.get(), af.get()) >= 0) {
                for (;;) {
                    const int r = avcodec_receive_packet(aEnc->context.get(), outPkt.get());
                    if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
                    if (r < 0) break;
                    av_packet_rescale_ts(outPkt.get(), aEnc->context->time_base, outAudio->time_base);
                    outPkt->stream_index = outAudio->index;
                    (void)av_interleaved_write_frame(outFmt.get(), outPkt.get());
                    ++result.copiedAudioPackets;
                }
            }
        }
        if (flush) {
            (void)avcodec_send_frame(aEnc->context.get(), nullptr);
            for (;;) {
                const int r = avcodec_receive_packet(aEnc->context.get(), outPkt.get());
                if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
                if (r < 0) break;
                av_packet_rescale_ts(outPkt.get(), aEnc->context->time_base, outAudio->time_base);
                outPkt->stream_index = outAudio->index;
                (void)av_interleaved_write_frame(outFmt.get(), outPkt.get());
                ++result.copiedAudioPackets;
            }
        }
        return core::Result<void>::ok();
    };

    auto processDecodedVideoFrame = [&]() -> core::Result<void> {
        bool wasPaused = false;
        bool wasPlaying = false;
        if (!waitWhilePausedOrPlaying(request, stop, wasPaused, wasPlaying)) {
            return core::Err(core::ErrorCode::Cancelled, "Upscaling cancelled");
        }
        if (wasPaused && onProgress) {
            UpscaleProgress p;
            p.paused = true;
            p.stageText = "Paused";
            onProgress(p);
        }

        const std::int64_t rawPts = (decFrame->best_effort_timestamp != AV_NOPTS_VALUE)
                                        ? decFrame->best_effort_timestamp
                                        : decFrame->pts;
        const double frameSec = (rawPts != AV_NOPTS_VALUE)
                                    ? static_cast<double>(rawPts) * av_q2d(inVideo->time_base)
                                    : (static_cast<double>(result.encodedVideoFrames) / fpsDouble);
        if (request.previewOnly) {
            if (frameSec + 0.005 < previewStart) return core::Result<void>::ok();
            if (frameSec >= previewEnd) {
                hitPreviewEnd = true;
                return core::Result<void>::ok();
            }
        }

        // Convert decoded input frame -> tightly packed RGBA8
        toRgba.reset(sws_getCachedContext(
            toRgba.release(),
            decFrame->width, decFrame->height, static_cast<AVPixelFormat>(decFrame->format),
            static_cast<int>(srcW), static_cast<int>(srcH), AV_PIX_FMT_RGBA,
            SWS_BILINEAR, nullptr, nullptr, nullptr));
        if (!toRgba) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to initialize input color converter");
        }
        const int* srcCoeffs = sws_getCoefficients(csMatrix);
        sws_setColorspaceDetails(toRgba.get(), srcCoeffs, srcRangeFull, srcCoeffs, 1, 0, 1 << 16, 1 << 16);
        std::uint8_t* rgbaDst[4] = {srcRgba.data(), nullptr, nullptr, nullptr};
        int rgbaDstStride[4] = {static_cast<int>(srcW * 4U), 0, 0, 0};
        sws_scale(toRgba.get(), decFrame->data, decFrame->linesize, 0, decFrame->height, rgbaDst, rgbaDstStride);

        // Run chosen upscaler backend
        if (request.quality == UpscaleQuality::High && esrganRunner) {
            ai::Picture srcPic(srcW, srcH);
            std::memcpy(srcPic.rgba.data(), srcRgba.data(), srcRgba.size());
            auto upRes = esrganRunner->upscaleFrame(srcPic, stop);
            if (!upRes) {
                return core::Err(upRes.error().code, upRes.error().message);
            }
            ai::Picture sized = (upRes->width == target.width && upRes->height == target.height)
                                    ? std::move(upRes.value())
                                    : ai::resizePicture(upRes.value(), target.width, target.height);
            std::memcpy(dstRgba.data(), sized.rgba.data(), dstRgba.size());
            firstTileUsed = esrganRunner->tileSizeUsed();
            backendLabel = "Real-ESRGAN " + esrganRunner->providerUsed();
        } else {
            bool gpuOk = false;
            if (!usedGpuFallbackToCpu) {
                render::GpuUpscaleOptions gpuOpts;
                gpuOpts.sharpness = request.sharpness;
                gpuOpts.noiseControl = request.noiseControl;
                gpuOpts.preferredTileSize = 512;
                gpuOpts.simulateFailureForTest = request.simulateGpuFailureForTest;
                int usedTile = 0;
                auto gpuRes = gpuUpscaler.upscaleRgba(
                    srcRgba.data(), srcW, srcH, target.width, target.height,
                    gpuOpts, dstRgba, &usedTile, stop);
                if (gpuRes.hasValue()) {
                    gpuOk = true;
                    firstTileUsed = usedTile;
                    backendLabel = (usedTile < 512) ? "GPU Small Tiles (Standard)" : "GPU (Standard)";
                } else if (gpuRes.error().code == core::ErrorCode::Cancelled) {
                    return gpuRes;
                } else {
                    usedGpuFallbackToCpu = true;
                    gpuUpscaler.release();
                }
            }
            if (!gpuOk) {
                // First-party CPU edge-aware fallback with local anti-ringing sharpening
                ai::Picture srcPic(srcW, srcH);
                std::memcpy(srcPic.rgba.data(), srcRgba.data(), srcRgba.size());
                ai::Picture cpuUp = ai::enlargePicture(srcPic, target.width, target.height, stop);
                if (stop.stop_requested()) {
                    return core::Err(core::ErrorCode::Cancelled, "Upscaling cancelled");
                }
                std::memcpy(dstRgba.data(), cpuUp.rgba.data(), dstRgba.size());
                firstTileUsed = 0;
                backendLabel = "CPU (Standard fallback)";
            }
        }

        // Convert upscaled RGBA8 -> encoder pixel format (NV12 / YUV420P)
        fromRgba.reset(sws_getCachedContext(
            fromRgba.release(),
            static_cast<int>(target.width), static_cast<int>(target.height), AV_PIX_FMT_RGBA,
            static_cast<int>(target.width), static_cast<int>(target.height), outEncPixFmt,
            SWS_BILINEAR, nullptr, nullptr, nullptr));
        if (!fromRgba) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to initialize output color converter");
        }
        sws_setColorspaceDetails(fromRgba.get(), srcCoeffs, 1, srcCoeffs, dstRangeFull, 0, 1 << 16, 1 << 16);
        av_frame_make_writable(encFrame.get());
        const std::uint8_t* rgbaSrc[4] = {dstRgba.data(), nullptr, nullptr, nullptr};
        int rgbaSrcStride[4] = {static_cast<int>(target.width * 4U), 0, 0, 0};
        sws_scale(fromRgba.get(), rgbaSrc, rgbaSrcStride, 0, static_cast<int>(target.height),
                  encFrame->data, encFrame->linesize);

        // Preserve exact frame timestamp (shifted to start at 0 for preview clips)
        const double shiftedSec = std::max(0.0, frameSec - previewStart);
        std::int64_t outPts = static_cast<std::int64_t>(std::llround(shiftedSec * 90000.0));
        if (outPts <= lastOutVideoPts) {
            outPts = lastOutVideoPts + 1;
        }
        lastOutVideoPts = outPts;
        encFrame->pts = outPts;
        encFrame->pict_type = AV_PICTURE_TYPE_NONE;

        if (const int rc = avcodec_send_frame(vEnc.context.get(), encFrame.get()); rc < 0) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to send video frame to encoder: " + avErrorStr(rc));
        }
        if (const auto fl = flushVideoEncoder(); !fl) return fl;
        ++result.encodedVideoFrames;

        if (onProgress) {
            const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - tStart).count();
            const double fps = elapsed > 1e-3 ? static_cast<double>(result.encodedVideoFrames) / elapsed : 0.0;
            const double prog01 = std::clamp(
                static_cast<double>(result.encodedVideoFrames) / static_cast<double>(totalEstFrames), 0.0, 0.99);
            const double remFrames = static_cast<double>(
                totalEstFrames > result.encodedVideoFrames ? (totalEstFrames - result.encodedVideoFrames) : 0);
            UpscaleProgress p;
            p.progress01 = prog01;
            p.completedFrames = result.encodedVideoFrames;
            p.totalFramesEstimate = totalEstFrames;
            p.measuredFps = fps;
            p.remainingSeconds = (fps > 1e-3) ? (remFrames / fps) : 0.0;
            p.pausedForPlayback = wasPlaying;
            p.stageText = wasPlaying ? "Slowed while timeline plays" : ("Upscaling with " + backendLabel);
            onProgress(p);
        }
        return core::Result<void>::ok();
    };

    const std::int64_t audioOffsetPts = (inAudioIdx >= 0 && previewStart > 0.0)
                                            ? static_cast<std::int64_t>(std::llround(
                                                  previewStart / av_q2d(inFmt->streams[inAudioIdx]->time_base)))
                                            : 0;

    for (;;) {
        if (stop.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Upscaling cancelled");
        }
        if (hitPreviewEnd) break;

        const int rc = av_read_frame(inFmt.get(), inPkt.get());
        if (rc == AVERROR_EOF) break;
        if (rc < 0) {
            return core::Err(core::ErrorCode::IoError, "Read error: " + avErrorStr(rc));
        }

        if (inPkt->stream_index == inVideoIdx) {
            if (avcodec_send_packet(vDec.get(), inPkt.get()) >= 0) {
                for (;;) {
                    const int dr = avcodec_receive_frame(vDec.get(), decFrame.get());
                    if (dr == AVERROR(EAGAIN) || dr == AVERROR_EOF) break;
                    if (dr < 0) {
                        av_packet_unref(inPkt.get());
                        return core::Err(core::ErrorCode::DecodeError, "Video decode error: " + avErrorStr(dr));
                    }
                    if (const auto pr = processDecodedVideoFrame(); !pr) {
                        av_packet_unref(inPkt.get());
                        return core::Err(pr.error().code, pr.error().message);
                    }
                    if (hitPreviewEnd) break;
                }
            }
            av_packet_unref(inPkt.get());
        } else if (inPkt->stream_index == inAudioIdx && outAudio != nullptr) {
            const AVStream* inAudio = inFmt->streams[inAudioIdx];
            const double pktSec = (inPkt->pts != AV_NOPTS_VALUE)
                                      ? static_cast<double>(inPkt->pts) * av_q2d(inAudio->time_base)
                                      : 0.0;
            if (request.previewOnly && (pktSec < previewStart || pktSec > previewEnd)) {
                av_packet_unref(inPkt.get());
                continue;
            }
            if (copyAudio) {
                if (inPkt->pts != AV_NOPTS_VALUE) inPkt->pts = std::max<std::int64_t>(0, inPkt->pts - audioOffsetPts);
                if (inPkt->dts != AV_NOPTS_VALUE) inPkt->dts = std::max<std::int64_t>(0, inPkt->dts - audioOffsetPts);
                inPkt->stream_index = outAudio->index;
                inPkt->pos = -1;
                av_packet_rescale_ts(inPkt.get(), inAudio->time_base, outAudio->time_base);
                (void)av_interleaved_write_frame(outFmt.get(), inPkt.get());
                ++result.copiedAudioPackets;
            } else if (aDec && swr && aFifo) {
                if (avcodec_send_packet(aDec.get(), inPkt.get()) >= 0) {
                    FramePtr adf(av_frame_alloc());
                    while (avcodec_receive_frame(aDec.get(), adf.get()) >= 0) {
                        const int outSamples = static_cast<int>(av_rescale_rnd(
                            swr_get_delay(swr.get(), aDec->sample_rate) + adf->nb_samples,
                            aEnc->context->sample_rate, aDec->sample_rate, AV_ROUND_UP));
                        FramePtr res(av_frame_alloc());
                        res->nb_samples = outSamples;
                        res->format = aEnc->sampleFormat;
                        av_channel_layout_copy(&res->ch_layout, &aEnc->context->ch_layout);
                        if (av_frame_get_buffer(res.get(), 0) >= 0) {
                            const int got = swr_convert(swr.get(), res->data, outSamples,
                                                        const_cast<const std::uint8_t**>(adf->data), adf->nb_samples);
                            if (got > 0) {
                                av_audio_fifo_write(aFifo.get(), reinterpret_cast<void**>(res->data), got);
                                result.reencodedAudio = true;
                            }
                        }
                        av_frame_unref(adf.get());
                    }
                    (void)encodeAudioFifo(false);
                }
            }
            av_packet_unref(inPkt.get());
        } else {
            av_packet_unref(inPkt.get());
        }
    }

    // Flush video decoder
    if (!hitPreviewEnd) {
        (void)avcodec_send_packet(vDec.get(), nullptr);
        for (;;) {
            const int dr = avcodec_receive_frame(vDec.get(), decFrame.get());
            if (dr == AVERROR(EAGAIN) || dr == AVERROR_EOF) break;
            if (dr < 0) break;
            if (const auto pr = processDecodedVideoFrame(); !pr) {
                return core::Err(pr.error().code, pr.error().message);
            }
        }
    }

    // Explicitly unload AI model BEFORE finalizing container
    if (esrganRunner) {
        esrganRunner->unload();
        esrganRunner.reset();
    }
    gpuUpscaler.release();

    // Flush encoders
    (void)avcodec_send_frame(vEnc.context.get(), nullptr);
    if (const auto fl = flushVideoEncoder(); !fl) return core::Err(fl.error().code, fl.error().message);
    if (!copyAudio) (void)encodeAudioFifo(true);

    if (const int rc = av_write_trailer(outFmt.get()); rc < 0) {
        return core::Err(core::ErrorCode::IoError, "Failed to finalize output video: " + avErrorStr(rc));
    }
    outFmt.reset();

    if (!atomicMoveReplace(tempPath, request.outputPath)) {
        return core::Err(core::ErrorCode::IoError, "Could not save finished upscaled video");
    }
    tempGuard.disarm();

    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - tStart).count();
    result.outputPath = request.outputPath;
    result.elapsedSeconds = elapsed;
    result.measuredFps = elapsed > 1e-4 ? static_cast<double>(result.encodedVideoFrames) / elapsed : 0.0;
    const double fullFramesEst = totalDurationSec > 0.0 ? (totalDurationSec * fpsDouble) : static_cast<double>(result.encodedVideoFrames);
    result.estimatedFullSeconds = result.measuredFps > 1e-4 ? (fullFramesEst / result.measuredFps) : 0.0;
    result.usedBackend = backendLabel;
    result.tileSizeUsed = firstTileUsed;
    result.fileBytes = fs::is_regular_file(request.outputPath, fsEc) ? fs::file_size(request.outputPath, fsEc) : 0ULL;
    result.modelUnloaded = !modelManager.isLoaded();

    if (onProgress) {
        UpscaleProgress done;
        done.progress01 = 1.0;
        done.completedFrames = result.encodedVideoFrames;
        done.totalFramesEstimate = result.encodedVideoFrames;
        done.measuredFps = result.measuredFps;
        done.remainingSeconds = 0.0;
        done.stageText = "Done";
        onProgress(done);
    }
    return result;
}

} // namespace cutpro::export_engine
