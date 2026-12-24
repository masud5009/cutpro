#include <cutpro/media/decode/video_decoder.h>

#include "ffmpeg_raii.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <thread>
#include <vector>

namespace cutpro::media {

namespace {

// 8-bit alpha of a frame in system memory; empty when it has none or is opaque everywhere
[[nodiscard]] std::vector<std::uint8_t> extractAlpha(const AVFrame& frame) {
    const auto format = static_cast<AVPixelFormat>(frame.format);
    const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(format);
    if (desc == nullptr || (desc->flags & AV_PIX_FMT_FLAG_ALPHA) == 0) {
        return {};
    }
    const auto width = static_cast<std::size_t>(frame.width);
    const auto height = static_cast<std::size_t>(frame.height);
    std::vector<std::uint8_t> out(width * height);
    bool opaque = true;
    if (format == AV_PIX_FMT_PAL8) {
        std::array<std::uint32_t, 256> palette{};
        std::memcpy(palette.data(), frame.data[1], sizeof(palette));
        for (std::size_t y = 0; y < height; ++y) {
            const std::uint8_t* row = frame.data[0] + static_cast<std::ptrdiff_t>(y) * frame.linesize[0];
            for (std::size_t x = 0; x < width; ++x) {
                const auto a = static_cast<std::uint8_t>(palette[row[x]] >> 24U);
                out[y * width + x] = a;
                opaque = opaque && a == 255;
            }
        }
    } else {
        const int component = desc->nb_components - 1;
        const int depth = desc->comp[component].depth;
        const auto top = static_cast<std::uint32_t>((1U << depth) - 1U);
        std::vector<std::uint16_t> line(width);
        for (std::size_t y = 0; y < height; ++y) {
            av_read_image_line2(line.data(), const_cast<const std::uint8_t**>(frame.data), frame.linesize, desc, 0,
                                static_cast<int>(y), component, frame.width, 0, sizeof(std::uint16_t));
            for (std::size_t x = 0; x < width; ++x) {
                const auto a = static_cast<std::uint8_t>((line[x] * 255U + top / 2U) / top);
                out[y * width + x] = a;
                opaque = opaque && a == 255;
            }
        }
    }
    return opaque ? std::vector<std::uint8_t>{} : out;
}

[[nodiscard]] int swsMatrix(core::MatrixCoefficients m) noexcept {
    switch (m) {
        case core::MatrixCoefficients::BT601: return SWS_CS_ITU601;
        case core::MatrixCoefficients::BT2020NCL: return SWS_CS_BT2020;
        default: return SWS_CS_ITU709;
    }
}

} // namespace

struct VideoDecoder::Impl {
    std::filesystem::path filePath;
    VideoDecoderOptions options;

    ffmpeg::FormatInputPtr fmtCtx;
    ffmpeg::CodecContextPtr codecCtx;
    ffmpeg::BufferRefPtr hwDeviceCtx;
    ffmpeg::SwsContextPtr swsCtx;
    const SwsContext* swsColorsSetOn = nullptr;
    core::ColorSpace swsColors;
    ffmpeg::PacketPtr scratchPkt;
    ffmpeg::FramePtr scratchFrame;
    ffmpeg::FramePtr scratchSwFrame;

    int videoStreamIndex = -1;
    AVPixelFormat expectedHwPixFmt = AV_PIX_FMT_NONE;
    ActiveDecodeBackend activeBackend = ActiveDecodeBackend::None;

    core::Rational streamRate{1, 1000};
    core::Rational nominalFps = core::kRate30;
    std::int64_t streamStartPts = 0;
    std::int64_t lastGeneratedPts = -1;
    core::ColorSpace streamColorSpace = core::ColorSpace::bt709Limited();

    std::shared_ptr<VideoFrame> lastDelivered;
    std::shared_ptr<VideoFrame> lookahead;
    bool demuxEof = false;
    bool codecEof = false;

    std::uint32_t fallbackCount = 0;
    std::uint64_t seekCount = 0;

    static AVPixelFormat selectHwFormatCallback(AVCodecContext* ctx,
                                                const AVPixelFormat* pixFmts) noexcept {
        const auto* self = static_cast<const Impl*>(ctx->opaque);
        if (self != nullptr && self->expectedHwPixFmt != AV_PIX_FMT_NONE) {
            for (const AVPixelFormat* p = pixFmts; *p != AV_PIX_FMT_NONE; ++p) {
                if (*p == self->expectedHwPixFmt) {
                    return *p;
                }
            }
        }
        // Stream profile is unsupported by the HW decoder: detach hw_device_ctx so software fallback proceeds cleanly
        if (ctx->hw_device_ctx != nullptr) {
            av_buffer_unref(&ctx->hw_device_ctx);
        }
        for (const AVPixelFormat* p = pixFmts; *p != AV_PIX_FMT_NONE; ++p) {
            const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(*p);
            if (desc != nullptr && (desc->flags & AV_PIX_FMT_FLAG_HWACCEL) == 0) {
                return *p;
            }
        }
        return pixFmts[0];
    }

    [[nodiscard]] core::Result<void> openDemuxer() {
        const std::string utf8Url = ffmpeg::pathToUtf8Url(filePath);
        AVFormatContext* rawFmt = nullptr;
        const int openRc = avformat_open_input(&rawFmt, utf8Url.c_str(), nullptr, nullptr);
        if (openRc < 0 || rawFmt == nullptr) {
            return core::Err(core::ErrorCode::IoError,
                             "VideoDecoder failed to open file: " + ffmpeg::errorToString(openRc));
        }
        fmtCtx.reset(rawFmt);

        const int infoRc = avformat_find_stream_info(fmtCtx.get(), nullptr);
        if (infoRc < 0) {
            return core::Err(core::ErrorCode::ParseError,
                             "avformat_find_stream_info failed: " + ffmpeg::errorToString(infoRc));
        }

        videoStreamIndex =
            av_find_best_stream(fmtCtx.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (videoStreamIndex < 0) {
            return core::Err(core::ErrorCode::NotFound, "No decodable video stream found in file");
        }

        const AVStream* st = fmtCtx->streams[videoStreamIndex];
        if (st->time_base.num <= 0 || st->time_base.den <= 0) {
            return core::Err(core::ErrorCode::ParseError, "Invalid video stream time_base");
        }
        streamRate = core::Rational{st->time_base.den, st->time_base.num};
        streamStartPts = (st->start_time != AV_NOPTS_VALUE) ? st->start_time : 0;

        AVRational guessedFps =
            av_guess_frame_rate(fmtCtx.get(), const_cast<AVStream*>(st), nullptr);
        nominalFps = ffmpeg::toCoreRational(guessedFps, core::kRate30);

        streamColorSpace = ffmpeg::mapColorSpace(
            st->codecpar->color_primaries,
            st->codecpar->color_trc,
            st->codecpar->color_space,
            st->codecpar->color_range,
            st->codecpar->width,
            st->codecpar->height);

        return core::Result<void>::ok();
    }

    [[nodiscard]] bool tryOpenBackend(ActiveDecodeBackend candidate) {
        const AVStream* st = fmtCtx->streams[videoStreamIndex];
        const AVCodecParameters* par = st->codecpar;

        const AVCodec* decoder = nullptr;
        AVHWDeviceType hwType = AV_HWDEVICE_TYPE_NONE;
        AVPixelFormat hwPixFmt = AV_PIX_FMT_NONE;

        if (candidate == ActiveDecodeBackend::Software) {
            decoder = avcodec_find_decoder(par->codec_id);
            if (decoder == nullptr) {
                return false;
            }
        } else {
            switch (candidate) {
                case ActiveDecodeBackend::D3D11VA:
                    hwType = AV_HWDEVICE_TYPE_D3D11VA;
                    break;
                case ActiveDecodeBackend::QSV:
                    hwType = AV_HWDEVICE_TYPE_QSV;
                    break;
                case ActiveDecodeBackend::AMF:
                    hwType = AV_HWDEVICE_TYPE_AMF;
                    break;
                default:
                    return false;
            }

            // First check standard decoder hw_config table
            const AVCodec* genericDec = avcodec_find_decoder(par->codec_id);
            if (genericDec != nullptr) {
                for (int i = 0;; ++i) {
                    const AVCodecHWConfig* cfg = avcodec_get_hw_config(genericDec, i);
                    if (cfg == nullptr) {
                        break;
                    }
                    if ((cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) != 0 &&
                        cfg->device_type == hwType) {
                        decoder = genericDec;
                        hwPixFmt = cfg->pix_fmt;
                        break;
                    }
                }
            }

            // For QSV, also probe dedicated *_qsv wrapper decoders if generic hwconfig wasn't matched
            if (decoder == nullptr && candidate == ActiveDecodeBackend::QSV) {
                const char* qsvName = nullptr;
                if (par->codec_id == AV_CODEC_ID_H264) qsvName = "h264_qsv";
                else if (par->codec_id == AV_CODEC_ID_HEVC) qsvName = "hevc_qsv";
                else if (par->codec_id == AV_CODEC_ID_AV1) qsvName = "av1_qsv";
                if (qsvName != nullptr) {
                    const AVCodec* qsvDec = avcodec_find_decoder_by_name(qsvName);
                    if (qsvDec != nullptr) {
                        decoder = qsvDec;
                        hwPixFmt = AV_PIX_FMT_QSV;
                    }
                }
            }

            if (decoder == nullptr) {
                return false;
            }
        }

        ffmpeg::BufferRefPtr newHwDevice;
        if (hwType != AV_HWDEVICE_TYPE_NONE) {
            AVBufferRef* rawHwRef = nullptr;
            if (av_hwdevice_ctx_create(&rawHwRef, hwType, nullptr, nullptr, 0) < 0 ||
                rawHwRef == nullptr) {
                return false;
            }
            newHwDevice.reset(rawHwRef);
        }

        ffmpeg::CodecContextPtr newCodecCtx(avcodec_alloc_context3(decoder));
        if (!newCodecCtx) {
            return false;
        }
        if (avcodec_parameters_to_context(newCodecCtx.get(), par) < 0) {
            return false;
        }
        newCodecCtx->pkt_timebase = st->time_base;

        if (newHwDevice) {
            expectedHwPixFmt = hwPixFmt;
            newCodecCtx->opaque = this;
            newCodecCtx->get_format = &Impl::selectHwFormatCallback;
            newCodecCtx->hw_device_ctx = av_buffer_ref(newHwDevice.get());
            if (newCodecCtx->hw_device_ctx == nullptr) {
                return false;
            }
        } else {
            expectedHwPixFmt = AV_PIX_FMT_NONE;
            const unsigned int hwConcurrency = std::max(1u, std::thread::hardware_concurrency());
            newCodecCtx->thread_count = static_cast<int>(std::min(4u, hwConcurrency));
            newCodecCtx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
        }

        if (avcodec_open2(newCodecCtx.get(), decoder, nullptr) < 0) {
            return false;
        }

        hwDeviceCtx = std::move(newHwDevice);
        codecCtx = std::move(newCodecCtx);
        activeBackend = candidate;
        return true;
    }

    [[nodiscard]] core::Result<void> initializeCodec() {
        std::vector<ActiveDecodeBackend> candidates;
        switch (options.hwMode) {
            case HwAccelMode::ForceSoftware:
                candidates = {ActiveDecodeBackend::Software};
                break;
            case HwAccelMode::ForceD3D11VA:
                candidates = {ActiveDecodeBackend::D3D11VA};
                break;
            case HwAccelMode::ForceQSV:
                candidates = {ActiveDecodeBackend::QSV};
                break;
            case HwAccelMode::ForceAMF:
                candidates = {ActiveDecodeBackend::AMF};
                break;
            case HwAccelMode::Auto:
                candidates = {
                    ActiveDecodeBackend::D3D11VA,
                    ActiveDecodeBackend::QSV,
                    ActiveDecodeBackend::AMF,
                    ActiveDecodeBackend::Software,
                };
                break;
        }

        if (options.hwMode != HwAccelMode::ForceSoftware &&
            options.hwMode != HwAccelMode::Auto && options.allowSoftwareFallback) {
            candidates.push_back(ActiveDecodeBackend::Software);
        }

        for (std::size_t i = 0; i < candidates.size(); ++i) {
            if (tryOpenBackend(candidates[i])) {
                if (i > 0 && candidates[i] == ActiveDecodeBackend::Software &&
                    options.hwMode != HwAccelMode::ForceSoftware) {
                    ++fallbackCount;
                }
                return core::Result<void>::ok();
            }
        }

        return core::Err(core::ErrorCode::InvalidState,
                         "Failed to initialize any requested video decoder backend");
    }

    [[nodiscard]] core::Result<std::shared_ptr<VideoFrame>> convertAvFrame(AVFrame* decoded) {
        const AVFrame* src = decoded;
        bool usedHw = false;

        const AVPixFmtDescriptor* rawDesc =
            av_pix_fmt_desc_get(static_cast<AVPixelFormat>(decoded->format));
        const bool isHwSurface =
            (decoded->hw_frames_ctx != nullptr) ||
            (rawDesc != nullptr && (rawDesc->flags & AV_PIX_FMT_FLAG_HWACCEL) != 0);

        if (isHwSurface) {
            if (options.simulateRuntimeHwTransferFailure) {
                return core::Err(core::ErrorCode::IoError,
                                 "Simulated runtime av_hwframe_transfer_data failure");
            }
            av_frame_unref(scratchSwFrame.get());
            const int xferRc = av_hwframe_transfer_data(scratchSwFrame.get(), decoded, 0);
            if (xferRc < 0) {
                return core::Err(core::ErrorCode::IoError,
                                 "av_hwframe_transfer_data failed: " +
                                     ffmpeg::errorToString(xferRc));
            }
            av_frame_copy_props(scratchSwFrame.get(), decoded);
            src = scratchSwFrame.get();
            usedHw = true;
        }

        if (src->width <= 0 || src->height <= 0) {
            return core::Err(core::ErrorCode::ParseError, "Decoded frame has invalid dimensions");
        }

        const auto srcFmt = static_cast<AVPixelFormat>(src->format);
        const AVPixFmtDescriptor* swDesc = av_pix_fmt_desc_get(srcFmt);
        const bool is10BitPlus =
            (swDesc != nullptr && swDesc->nb_components > 0 && swDesc->comp[0].depth > 8);

        const VideoPixelFormat targetFormat =
            is10BitPlus ? VideoPixelFormat::P010LE : VideoPixelFormat::NV12;
        const AVPixelFormat targetAvFmt =
            is10BitPlus ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;

        auto out = std::make_shared<VideoFrame>();
        out->format = targetFormat;
        out->width = static_cast<std::uint32_t>(src->width);
        out->height = static_cast<std::uint32_t>(src->height);
        out->colorSpace = ffmpeg::mapColorSpace(
            src->color_primaries != AVCOL_PRI_UNSPECIFIED
                ? src->color_primaries
                : fmtCtx->streams[videoStreamIndex]->codecpar->color_primaries,
            src->color_trc != AVCOL_TRC_UNSPECIFIED
                ? src->color_trc
                : fmtCtx->streams[videoStreamIndex]->codecpar->color_trc,
            src->colorspace != AVCOL_SPC_UNSPECIFIED
                ? src->colorspace
                : fmtCtx->streams[videoStreamIndex]->codecpar->color_space,
            src->color_range != AVCOL_RANGE_UNSPECIFIED
                ? src->color_range
                : fmtCtx->streams[videoStreamIndex]->codecpar->color_range,
            src->width,
            src->height);
        const bool isRgb = swDesc != nullptr && ((swDesc->flags & AV_PIX_FMT_FLAG_RGB) != 0 || srcFmt == AV_PIX_FMT_PAL8);
        if (isRgb) {
            // Pictures and RGB video become full range BT.709, whatever their size is
            out->colorSpace.matrix = core::MatrixCoefficients::BT709;
            out->colorSpace.range = core::ColorRange::Full;
        } else if (srcFmt == AV_PIX_FMT_YUVJ420P || srcFmt == AV_PIX_FMT_YUVJ422P || srcFmt == AV_PIX_FMT_YUVJ444P ||
                   srcFmt == AV_PIX_FMT_YUVJ440P) {
            out->colorSpace.range = core::ColorRange::Full;
        }
        const std::uint32_t uvRows = (out->height + 1U) / 2U;
        const std::uint32_t uvCols = (out->width + 1U) / 2U;

        if (targetFormat == VideoPixelFormat::P010LE) {
            out->strideY = out->width * 2U;
            out->strideUV = uvCols * 4U;
        } else {
            out->strideY = out->width;
            out->strideUV = uvCols * 2U;
        }

        out->planeY.resize(static_cast<std::size_t>(out->height) * out->strideY);
        out->planeUV.resize(static_cast<std::size_t>(uvRows) * out->strideUV);

        if (srcFmt == targetAvFmt && src->data[0] != nullptr && src->data[1] != nullptr) {
            // Fast direct row-by-row copy from NV12 / P010LE planes
            for (std::uint32_t y = 0; y < out->height; ++y) {
                std::memcpy(
                    out->planeY.data() + static_cast<std::size_t>(y) * out->strideY,
                    src->data[0] + static_cast<std::ptrdiff_t>(y) * src->linesize[0],
                    out->strideY);
            }
            for (std::uint32_t y = 0; y < uvRows; ++y) {
                std::memcpy(
                    out->planeUV.data() + static_cast<std::size_t>(y) * out->strideUV,
                    src->data[1] + static_cast<std::ptrdiff_t>(y) * src->linesize[1],
                    out->strideUV);
            }
        } else {
            SwsContext* cachedSws = sws_getCachedContext(
                swsCtx.release(),
                src->width,
                src->height,
                srcFmt,
                src->width,
                src->height,
                targetAvFmt,
                SWS_BILINEAR,
                nullptr,
                nullptr,
                nullptr);
            if (cachedSws == nullptr) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "sws_getCachedContext failed for NV12/P010 conversion");
            }
            swsCtx.reset(cachedSws);
            // Keep the matrix and the range of the source, so the frame is what its label says
            if (swsColorsSetOn != cachedSws || swsColors != out->colorSpace) {
                const int matrix = swsMatrix(out->colorSpace.matrix);
                const int full = out->colorSpace.range == core::ColorRange::Full ? 1 : 0;
                (void)sws_setColorspaceDetails(cachedSws, sws_getCoefficients(matrix), full, sws_getCoefficients(matrix), full,
                                               0, 1 << 16, 1 << 16);
                swsColorsSetOn = cachedSws;
                swsColors = out->colorSpace;
            }

            std::uint8_t* dstData[4] = {
                out->planeY.data(), out->planeUV.data(), nullptr, nullptr};
            int dstLinesize[4] = {
                static_cast<int>(out->strideY), static_cast<int>(out->strideUV), 0, 0};

            const int scaledH = sws_scale(
                swsCtx.get(), src->data, src->linesize, 0, src->height, dstData, dstLinesize);
            if (scaledH <= 0) {
                return core::Err(core::ErrorCode::InvalidState, "sws_scale failed");
            }
        }

        if (!usedHw) {
            out->planeA = extractAlpha(*src);
        }

        // Timestamp & VFR initial duration calculation
        std::int64_t rawPts = (src->best_effort_timestamp != AV_NOPTS_VALUE)
                                  ? src->best_effort_timestamp
                                  : src->pts;
        std::int64_t relTicks = 0;
        if (rawPts != AV_NOPTS_VALUE) {
            relTicks = std::max<std::int64_t>(0, rawPts - streamStartPts);
        } else {
            const std::int64_t stepTicks =
                std::max<std::int64_t>(1, core::RationalTime{1, nominalFps}
                                              .rescaledTo(streamRate, core::RoundingMode::Nearest)
                                              .value());
            relTicks = (lastGeneratedPts < 0) ? 0 : (lastGeneratedPts + stepTicks);
        }
        lastGeneratedPts = relTicks;
        out->pts = core::RationalTime{relTicks, streamRate};

        if (src->duration > 0) {
            out->duration = core::RationalTime{src->duration, streamRate};
        } else {
            const std::int64_t nomTicks =
                std::max<std::int64_t>(1, core::RationalTime{1, nominalFps}
                                              .rescaledTo(streamRate, core::RoundingMode::Ceil)
                                              .value());
            out->duration = core::RationalTime{nomTicks, streamRate};
        }

        out->usedHardwareDecode = usedHw;
        out->backend = usedHw ? activeBackend : ActiveDecodeBackend::Software;
        return out;
    }

    // Returns nullptr when stream reaches clean EOF
    [[nodiscard]] core::Result<std::shared_ptr<VideoFrame>> pullNextFrame(
        std::stop_token stopToken,
        bool& outNeedsSoftwareFallback) {
        outNeedsSoftwareFallback = false;

        while (!codecEof) {
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::InvalidState, "Video decode cancelled via stop_token");
            }

            av_frame_unref(scratchFrame.get());
            const int recvRc = avcodec_receive_frame(codecCtx.get(), scratchFrame.get());
            if (recvRc == 0) {
                auto conv = convertAvFrame(scratchFrame.get());
                av_frame_unref(scratchFrame.get());
                if (!conv) {
                    if (activeBackend != ActiveDecodeBackend::Software &&
                        options.allowSoftwareFallback) {
                        outNeedsSoftwareFallback = true;
                    }
                    return conv;
                }
                return conv;
            }

            if (recvRc == AVERROR_EOF) {
                codecEof = true;
                return std::shared_ptr<VideoFrame>{nullptr};
            }

            if (recvRc != AVERROR(EAGAIN)) {
                if (activeBackend != ActiveDecodeBackend::Software &&
                    options.allowSoftwareFallback) {
                    outNeedsSoftwareFallback = true;
                }
                return core::Err(core::ErrorCode::ParseError,
                                 "avcodec_receive_frame failed: " + ffmpeg::errorToString(recvRc));
            }

            // Need to feed more demuxed video packets
            while (!demuxEof) {
                if (stopToken.stop_requested()) {
                    return core::Err(core::ErrorCode::InvalidState,
                                     "Video decode cancelled via stop_token");
                }
                const int readRc = av_read_frame(fmtCtx.get(), scratchPkt.get());
                if (readRc == AVERROR_EOF || readRc < 0) {
                    demuxEof = true;
                    (void)avcodec_send_packet(codecCtx.get(), nullptr);
                    break;
                }
                if (scratchPkt->stream_index != videoStreamIndex) {
                    av_packet_unref(scratchPkt.get());
                    continue;
                }

                const int sendRc = avcodec_send_packet(codecCtx.get(), scratchPkt.get());
                av_packet_unref(scratchPkt.get());
                if (sendRc < 0 && sendRc != AVERROR(EAGAIN)) {
                    if (activeBackend != ActiveDecodeBackend::Software &&
                        options.allowSoftwareFallback) {
                        outNeedsSoftwareFallback = true;
                        return core::Err(core::ErrorCode::ParseError,
                                         "HW avcodec_send_packet failed");
                    }
                }
                break;
            }
        }

        return std::shared_ptr<VideoFrame>{nullptr};
    }

    [[nodiscard]] bool isStill() const noexcept {
        const std::string_view container = fmtCtx->iformat != nullptr ? fmtCtx->iformat->name : "";
        return container == "image2" || container.ends_with("_pipe");
    }

    void seekToTimestamp(const core::RationalTime& queryPts) {
        const std::int64_t relTicks =
            std::max<std::int64_t>(0, queryPts.rescaledTo(streamRate, core::RoundingMode::Floor).value());
        const std::int64_t targetStreamTs = streamStartPts + relTicks;

        // The only packet of a picture file is already waiting in the demuxer, and seeking would
        // discard it for good
        if (!isStill()) {
            (void)av_seek_frame(fmtCtx.get(), videoStreamIndex, targetStreamTs, AVSEEK_FLAG_BACKWARD);
        }
        avcodec_flush_buffers(codecCtx.get());

        lastDelivered.reset();
        lookahead.reset();
        demuxEof = false;
        codecEof = false;
        lastGeneratedPts = -1;
        ++seekCount;
    }

    [[nodiscard]] core::Result<void> fallbackToSoftwareAtRuntime() {
        codecCtx.reset();
        hwDeviceCtx.reset();
        expectedHwPixFmt = AV_PIX_FMT_NONE;
        if (!tryOpenBackend(ActiveDecodeBackend::Software)) {
            return core::Err(core::ErrorCode::InvalidState,
                             "Runtime fallback to software video decoder failed");
        }
        ++fallbackCount;
        lastDelivered.reset();
        lookahead.reset();
        demuxEof = false;
        codecEof = false;
        lastGeneratedPts = -1;
        return core::Result<void>::ok();
    }

    [[nodiscard]] core::Result<std::shared_ptr<const VideoFrame>> decodeFrameInternal(
        const core::RationalTime& targetPts,
        std::stop_token stopToken,
        bool allowFallbackRetry) {
        if (!targetPts.isValid()) {
            return core::Err(core::ErrorCode::InvalidArgument,
                             "Invalid targetPts passed to decodeFrameAt");
        }

        if (isStill() && lastDelivered != nullptr) {
            return lastDelivered; // One picture for every time
        }

        const core::RationalTime queryPts =
            targetPts.isNegative() ? core::RationalTime{0, streamRate} : targetPts;

        // 1. Exact current-frame hit (no seek, no decode)
        if (lastDelivered != nullptr && queryPts >= lastDelivered->pts) {
            if (codecEof || queryPts < (lastDelivered->pts + lastDelivered->duration)) {
                return lastDelivered;
            }
        }

        // 2. Decide sequential-forward decode vs backward/long-jump seek
        const bool canDecodeForward =
            (lastDelivered != nullptr) && !codecEof && (queryPts >= lastDelivered->pts) &&
            ((queryPts - lastDelivered->pts) <= options.maxSequentialForwardSpan);

        if (!canDecodeForward) {
            seekToTimestamp(queryPts);
        }

        // 3. Advance with 1-frame lookahead so VFR frame durations (next.pts - curr.pts) are exact
        bool needsSwFallback = false;
        std::shared_ptr<VideoFrame> curr;
        if (lookahead != nullptr) {
            curr = std::move(lookahead);
        } else {
            auto firstRes = pullNextFrame(stopToken, needsSwFallback);
            if (!firstRes) {
                if (needsSwFallback && allowFallbackRetry) {
                    if (const auto fb = fallbackToSoftwareAtRuntime(); !fb) {
                        return core::Err(fb.error().code, fb.error().message);
                    }
                    return decodeFrameInternal(targetPts, stopToken, /*allowFallbackRetry=*/false);
                }
                return core::Err(firstRes.error().code, firstRes.error().message);
            }
            curr = std::move(firstRes.value());
        }

        if (curr == nullptr) {
            if (lastDelivered != nullptr) {
                return lastDelivered;
            }
            return core::Err(core::ErrorCode::ParseError,
                             "Video stream yielded zero decodable frames");
        }

        for (;;) {
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Video decode cancelled via stop_token");
            }

            auto nextRes = pullNextFrame(stopToken, needsSwFallback);
            if (!nextRes) {
                if (needsSwFallback && allowFallbackRetry) {
                    if (const auto fb = fallbackToSoftwareAtRuntime(); !fb) {
                        return core::Err(fb.error().code, fb.error().message);
                    }
                    return decodeFrameInternal(targetPts, stopToken, /*allowFallbackRetry=*/false);
                }
                return core::Err(nextRes.error().code, nextRes.error().message);
            }

            std::shared_ptr<VideoFrame> next = std::move(nextRes.value());
            if (next == nullptr) {
                // Reached EOF: `curr` is the final frame in the stream
                lastDelivered = curr;
                return curr;
            }

            if (next->pts > curr->pts) {
                curr->duration = (next->pts - curr->pts).rescaledTo(streamRate);
            }

            if (queryPts < next->pts) {
                lastDelivered = curr;
                lookahead = std::move(next);
                return curr;
            }

            curr = std::move(next);
        }
    }

    [[nodiscard]] core::Result<std::vector<std::shared_ptr<const VideoFrame>>> decodeRangeInternal(
        const core::RationalTime& windowStartPts,
        const core::RationalTime& windowEndPts,
        std::size_t maxFrames,
        std::stop_token stopToken,
        bool allowFallbackRetry) {
        if (!windowStartPts.isValid() || !windowEndPts.isValid()) {
            return core::Err(core::ErrorCode::InvalidArgument,
                             "Invalid windowStartPts or windowEndPts in decodeRange");
        }

        if (isStill() && lastDelivered != nullptr) {
            return std::vector<std::shared_ptr<const VideoFrame>>{lastDelivered};
        }

        const core::RationalTime startPts =
            windowStartPts.isNegative() ? core::RationalTime{0, streamRate} : windowStartPts;
        const core::RationalTime endPts = (windowEndPts < startPts) ? startPts : windowEndPts;
        const std::size_t boundedCap = std::max<std::size_t>(1, maxFrames);

        const bool canContinueFromCurrent =
            (lastDelivered != nullptr) && !codecEof && (startPts >= lastDelivered->pts) &&
            ((startPts - lastDelivered->pts) <= options.maxSequentialForwardSpan);

        if (!canContinueFromCurrent) {
            seekToTimestamp(startPts);
        }

        bool needsSwFallback = false;
        std::shared_ptr<VideoFrame> curr;
        if (lookahead != nullptr) {
            curr = std::move(lookahead);
        } else if (canContinueFromCurrent && lastDelivered != nullptr &&
                   startPts < (lastDelivered->pts + lastDelivered->duration)) {
            curr = std::make_shared<VideoFrame>(*lastDelivered);
        } else {
            auto firstRes = pullNextFrame(stopToken, needsSwFallback);
            if (!firstRes) {
                if (needsSwFallback && allowFallbackRetry) {
                    if (const auto fb = fallbackToSoftwareAtRuntime(); !fb) {
                        return core::Err(fb.error().code, fb.error().message);
                    }
                    return decodeRangeInternal(
                        windowStartPts, windowEndPts, maxFrames, stopToken, /*allowFallbackRetry=*/false);
                }
                return core::Err(firstRes.error().code, firstRes.error().message);
            }
            curr = std::move(firstRes.value());
        }

        if (curr == nullptr) {
            if (lastDelivered != nullptr) {
                return std::vector<std::shared_ptr<const VideoFrame>>{lastDelivered};
            }
            return core::Err(core::ErrorCode::ParseError,
                             "Video stream yielded zero decodable frames in decodeRange");
        }

        // Keep a rolling bounded deque/vector of the latest `boundedCap` frames inside `[startPts, endPts]`
        // so `endPts` (the immediate reverse target!) is guaranteed to be included even if `[startPts, endPts]`
        // spans slightly more than `boundedCap` frames!
        std::vector<std::shared_ptr<const VideoFrame>> collected;
        collected.reserve(std::min<std::size_t>(boundedCap, 64));

        for (;;) {
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Video decodeRange cancelled via stop_token");
            }

            auto nextRes = pullNextFrame(stopToken, needsSwFallback);
            if (!nextRes) {
                if (needsSwFallback && allowFallbackRetry) {
                    if (const auto fb = fallbackToSoftwareAtRuntime(); !fb) {
                        return core::Err(fb.error().code, fb.error().message);
                    }
                    return decodeRangeInternal(
                        windowStartPts, windowEndPts, maxFrames, stopToken, /*allowFallbackRetry=*/false);
                }
                return core::Err(nextRes.error().code, nextRes.error().message);
            }

            std::shared_ptr<VideoFrame> next = std::move(nextRes.value());
            if (next == nullptr) {
                lastDelivered = curr;
                if ((curr->pts + curr->duration) > startPts || collected.empty()) {
                    if (collected.size() >= boundedCap) {
                        collected.erase(collected.begin());
                    }
                    collected.push_back(curr);
                }
                break;
            }

            if (next->pts > curr->pts) {
                curr->duration = (next->pts - curr->pts).rescaledTo(streamRate);
            }

            const bool overlapsWindow =
                (curr->pts <= endPts) && ((curr->pts + curr->duration) > startPts);
            if (overlapsWindow) {
                if (collected.size() >= boundedCap) {
                    collected.erase(collected.begin());
                }
                collected.push_back(curr);
            }

            if (endPts < next->pts) {
                lastDelivered = curr;
                lookahead = std::move(next);
                if (collected.empty()) {
                    collected.push_back(curr);
                }
                break;
            }

            curr = std::move(next);
        }

        return collected;
    }
};

VideoDecoder::VideoDecoder() : impl_(std::make_unique<Impl>()) {}
VideoDecoder::~VideoDecoder() = default;
VideoDecoder::VideoDecoder(VideoDecoder&&) noexcept = default;
VideoDecoder& VideoDecoder::operator=(VideoDecoder&&) noexcept = default;

core::Result<std::unique_ptr<VideoDecoder>> VideoDecoder::open(
    const std::filesystem::path& filePath,
    const VideoDecoderOptions& options) {
    if (filePath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "VideoDecoder filePath is empty");
    }

    auto decoder = std::unique_ptr<VideoDecoder>(new VideoDecoder());
    decoder->impl_->filePath = filePath;
    decoder->impl_->options = options;
    decoder->impl_->scratchPkt = ffmpeg::makePacket();
    decoder->impl_->scratchFrame = ffmpeg::makeFrame();
    decoder->impl_->scratchSwFrame = ffmpeg::makeFrame();

    if (!decoder->impl_->scratchPkt || !decoder->impl_->scratchFrame ||
        !decoder->impl_->scratchSwFrame) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to allocate FFmpeg frame/packet");
    }

    if (const auto demuxRes = decoder->impl_->openDemuxer(); !demuxRes) {
        return core::Err(demuxRes.error().code, demuxRes.error().message);
    }
    if (const auto codecRes = decoder->impl_->initializeCodec(); !codecRes) {
        return core::Err(codecRes.error().code, codecRes.error().message);
    }

    return decoder;
}

core::Result<std::shared_ptr<const VideoFrame>> VideoDecoder::decodeFrameAt(
    const core::RationalTime& targetPts,
    std::stop_token stopToken) {
    return impl_->decodeFrameInternal(targetPts, stopToken, /*allowFallbackRetry=*/true);
}

core::Result<std::vector<std::shared_ptr<const VideoFrame>>> VideoDecoder::decodeRange(
    const core::RationalTime& windowStartPts,
    const core::RationalTime& windowEndPts,
    std::size_t maxFrames,
    std::stop_token stopToken) {
    return impl_->decodeRangeInternal(
        windowStartPts, windowEndPts, maxFrames, stopToken, /*allowFallbackRetry=*/true);
}

ActiveDecodeBackend VideoDecoder::activeBackend() const noexcept {
    return impl_->activeBackend;
}

std::uint32_t VideoDecoder::fallbackCount() const noexcept {
    return impl_->fallbackCount;
}

std::uint64_t VideoDecoder::seekCount() const noexcept {
    return impl_->seekCount;
}

const std::filesystem::path& VideoDecoder::filePath() const noexcept {
    return impl_->filePath;
}

} // namespace cutpro::media
