#include <cutpro/media/proxy/proxy_generator.h>

#include <cutpro/media/probe/media_prober.h>

#include "ffmpeg_raii.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace cutpro::media {

namespace {

class TempFileGuard {
public:
    explicit TempFileGuard(std::filesystem::path tempPath) noexcept
        : tempPath_(std::move(tempPath)) {}

    ~TempFileGuard() {
        if (armed_ && !tempPath_.empty()) {
            std::error_code ec;
            std::filesystem::remove(tempPath_, ec);
        }
    }

    TempFileGuard(const TempFileGuard&) = delete;
    TempFileGuard& operator=(const TempFileGuard&) = delete;

    void disarm() noexcept { armed_ = false; }

private:
    std::filesystem::path tempPath_;
    bool armed_ = true;
};

[[nodiscard]] std::uint32_t roundToEvenAtLeast2(double val) noexcept {
    const auto rounded = static_cast<std::int64_t>(std::llround(val));
    const std::int64_t even = (rounded + 1) & ~std::int64_t{1};
    return static_cast<std::uint32_t>(std::max<std::int64_t>(2, even));
}

[[nodiscard]] bool codecSupportsPixFmt(const AVCodec* codec, AVPixelFormat targetFmt) noexcept {
    const void* rawFmts = nullptr;
    int numFmts = 0;
    if (avcodec_get_supported_config(
            nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &rawFmts, &numFmts) < 0 ||
        rawFmts == nullptr || numFmts <= 0) {
        return true; // Unknown list -> allow open attempt
    }
    const auto* fmts = static_cast<const AVPixelFormat*>(rawFmts);
    for (int i = 0; i < numFmts; ++i) {
        if (fmts[i] == targetFmt) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] std::vector<const char*> candidateVideoEncoders(ProxyEncoderPreference pref,
                                                              const std::string& lastWorkingAuto) {
    switch (pref) {
        case ProxyEncoderPreference::ForceQSV:
            return {"h264_qsv"};
        case ProxyEncoderPreference::ForceAMF:
            return {"h264_amf"};
        case ProxyEncoderPreference::ForceMediaFoundation:
            return {"h264_mf"};
        case ProxyEncoderPreference::Auto:
        default: {
            std::vector<const char*> order = {"h264_qsv", "h264_amf", "h264_mf"};
            if (!lastWorkingAuto.empty()) {
                auto it = std::find_if(order.begin(), order.end(), [&](const char* name) {
                    return lastWorkingAuto == name;
                });
                if (it != order.end() && it != order.begin()) {
                    const char* hit = *it;
                    order.erase(it);
                    order.insert(order.begin(), hit);
                }
            }
            return order;
        }
    }
}

[[nodiscard]] int selectSwsColorTable(AVColorSpace cs, int width, int height) noexcept {
    switch (cs) {
        case AVCOL_SPC_BT2020_NCL:
        case AVCOL_SPC_BT2020_CL:
            return SWS_CS_BT2020;
        case AVCOL_SPC_BT470BG:
        case AVCOL_SPC_SMPTE170M:
            return SWS_CS_ITU601;
        case AVCOL_SPC_SMPTE240M:
            return SWS_CS_SMPTE240M;
        case AVCOL_SPC_BT709:
            return SWS_CS_ITU709;
        default:
            return (width >= 1280 || height >= 720) ? SWS_CS_ITU709 : SWS_CS_ITU601;
    }
}

void configureProxyRangeSws(SwsContext* sws,
                            int srcColorTable,
                            bool srcFullRange,
                            int dstColorTable,
                            bool dstFullRange) noexcept {
    if (sws == nullptr) {
        return;
    }
    const int* srcCoeffs = sws_getCoefficients(srcColorTable);
    const int* dstCoeffs = sws_getCoefficients(dstColorTable);
    (void)sws_setColorspaceDetails(
        sws, srcCoeffs, srcFullRange ? 1 : 0, dstCoeffs, dstFullRange ? 1 : 0, 0, 1 << 16, 1 << 16);
}

struct ExplicitProxyColorSignaling {
    AVColorPrimaries primaries = AVCOL_PRI_BT709;
    AVColorTransferCharacteristic trc = AVCOL_TRC_BT709;
    AVColorSpace space = AVCOL_SPC_BT709;
    AVColorRange range = AVCOL_RANGE_MPEG; // Explicit Limited Range so HW H.264 encoders never clip
    int swsTable = SWS_CS_ITU709;
};

[[nodiscard]] ExplicitProxyColorSignaling determineProxyColorSignaling(
    const AVCodecParameters* srcPar,
    int srcWidth,
    int srcHeight) noexcept {
    const core::ColorSpace mapped = ffmpeg::mapColorSpace(
        srcPar != nullptr ? srcPar->color_primaries : AVCOL_PRI_UNSPECIFIED,
        srcPar != nullptr ? srcPar->color_trc : AVCOL_TRC_UNSPECIFIED,
        srcPar != nullptr ? srcPar->color_space : AVCOL_SPC_UNSPECIFIED,
        srcPar != nullptr ? srcPar->color_range : AVCOL_RANGE_UNSPECIFIED,
        srcWidth,
        srcHeight);

    ExplicitProxyColorSignaling out;
    switch (mapped.matrix) {
        case core::MatrixCoefficients::BT2020NCL:
            out.primaries = AVCOL_PRI_BT2020;
            out.space = AVCOL_SPC_BT2020_NCL;
            out.swsTable = SWS_CS_BT2020;
            break;
        case core::MatrixCoefficients::BT601:
            out.primaries = AVCOL_PRI_SMPTE170M;
            out.space = AVCOL_SPC_SMPTE170M;
            out.swsTable = SWS_CS_ITU601;
            break;
        case core::MatrixCoefficients::BT709:
        case core::MatrixCoefficients::IdentityRGB:
        default:
            out.primaries = AVCOL_PRI_BT709;
            out.space = AVCOL_SPC_BT709;
            out.swsTable = SWS_CS_ITU709;
            break;
    }
    if (srcPar != nullptr && srcPar->color_trc != AVCOL_TRC_UNSPECIFIED) {
        out.trc = srcPar->color_trc;
    }
    out.range = AVCOL_RANGE_MPEG;
    return out;
}

struct OpenedVideoEncoder {
    ffmpeg::CodecContextPtr ctx;
    const AVCodec* codec = nullptr;
    AVPixelFormat pixFmt = AV_PIX_FMT_NV12;
};

[[nodiscard]] std::optional<OpenedVideoEncoder> openProxyVideoEncoder(
    ProxyEncoderPreference pref,
    int dstWidth,
    int dstHeight,
    AVRational timeBase,
    AVRational frameRate,
    const ProxyProfile& profile,
    const ExplicitProxyColorSignaling& proxyColor,
    int oformatFlags) {
    static std::mutex sAutoCacheMutex;
    static std::string sLastWorkingAutoEncoder;

    std::string cachedAuto;
    if (pref == ProxyEncoderPreference::Auto) {
        std::scoped_lock lock(sAutoCacheMutex);
        cachedAuto = sLastWorkingAutoEncoder;
    }

    const AVPixelFormat pixCandidates[] = {AV_PIX_FMT_NV12, AV_PIX_FMT_YUV420P};
    for (const char* encName : candidateVideoEncoders(pref, cachedAuto)) {
        const AVCodec* codec = avcodec_find_encoder_by_name(encName);
        if (codec == nullptr) {
            continue;
        }
        for (const AVPixelFormat pixFmt : pixCandidates) {
            if (!codecSupportsPixFmt(codec, pixFmt)) {
                continue;
            }
            for (int attempt = 0; attempt < 2; ++attempt) {
                ffmpeg::CodecContextPtr ctx(avcodec_alloc_context3(codec));
                if (!ctx) {
                    continue;
                }
                ctx->width = dstWidth;
                ctx->height = dstHeight;
                ctx->time_base = timeBase;
                ctx->framerate = frameRate;
                ctx->bit_rate = static_cast<std::int64_t>(profile.targetBitrateBps);
                ctx->gop_size = static_cast<int>(profile.gopSize);
                if (attempt == 0) {
                    ctx->max_b_frames = static_cast<int>(profile.maxBFrames);
                }
                ctx->pix_fmt = pixFmt;

                ctx->color_primaries = proxyColor.primaries;
                ctx->color_trc = proxyColor.trc;
                ctx->colorspace = proxyColor.space;
                ctx->color_range = proxyColor.range;
                if ((oformatFlags & AVFMT_GLOBALHEADER) != 0) {
                    ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
                }

                if (avcodec_open2(ctx.get(), codec, nullptr) == 0) {
                    if (pref == ProxyEncoderPreference::Auto) {
                        std::scoped_lock lock(sAutoCacheMutex);
                        sLastWorkingAutoEncoder = codec->name;
                    }
                    return OpenedVideoEncoder{std::move(ctx), codec, pixFmt};
                }
            }
        }
    }
    return std::nullopt;
}

struct AudioTranscoder {
    bool active = false;
    bool streamCopy = false;
    int inStreamIndex = -1;
    AVStream* inStream = nullptr;
    AVStream* outStream = nullptr;
    std::string codecLabel = "none";

    ffmpeg::CodecContextPtr decCtx;
    ffmpeg::CodecContextPtr encCtx;
    ffmpeg::SwrContextPtr swrCtx;
    ffmpeg::AudioFifoPtr fifo;
    AVSampleFormat encSampleFmt = AV_SAMPLE_FMT_FLTP;
    int channels = 0;
    int sampleRate = 48000;
    int frameSize = 1024;
    std::int64_t nextAudioPts = 0;
};

[[nodiscard]] bool initAudioPipeline(AVFormatContext* inFmt,
                                     AVFormatContext* outFmt,
                                     AudioTranscoder& audio) {
    const int aIdx = av_find_best_stream(inFmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (aIdx < 0) {
        return true; // Video-only source is completely valid
    }

    AVStream* inSt = inFmt->streams[aIdx];
    audio.inStreamIndex = aIdx;
    audio.inStream = inSt;

    // Stream-copy MP4-native compressed audio (AAC / MP3) directly
    const AVCodecID inCodecId = inSt->codecpar->codec_id;
    if ((inCodecId == AV_CODEC_ID_AAC || inCodecId == AV_CODEC_ID_MP3) &&
        avformat_query_codec(outFmt->oformat, inCodecId, FF_COMPLIANCE_NORMAL) == 1) {
        AVStream* outSt = avformat_new_stream(outFmt, nullptr);
        if (outSt == nullptr || avcodec_parameters_copy(outSt->codecpar, inSt->codecpar) < 0) {
            return false;
        }
        outSt->codecpar->codec_tag = 0;
        outSt->time_base = inSt->time_base;
        audio.active = true;
        audio.streamCopy = true;
        audio.outStream = outSt;
        audio.codecLabel = "copy";
        return true;
    }

    // Otherwise decode + transcode to LGPL AAC (`aac` -> `aac_mf`)
    const AVCodec* decCodec = avcodec_find_decoder(inCodecId);
    if (decCodec == nullptr) {
        return true; // Skip undecodable audio track gracefully rather than failing video proxy
    }
    ffmpeg::CodecContextPtr decCtx(avcodec_alloc_context3(decCodec));
    if (!decCtx || avcodec_parameters_to_context(decCtx.get(), inSt->codecpar) < 0 ||
        avcodec_open2(decCtx.get(), decCodec, nullptr) < 0) {
        return false;
    }
    if (decCtx->ch_layout.nb_channels <= 0) {
        av_channel_layout_default(&decCtx->ch_layout, 2);
    }

    const int outChannels = std::clamp(decCtx->ch_layout.nb_channels, 1, 2);
    const int outRate = (decCtx->sample_rate > 0) ? decCtx->sample_rate : 48000;

    const char* aacCandidates[] = {"aac", "aac_mf"};
    const AVCodec* encCodec = nullptr;
    ffmpeg::CodecContextPtr encCtx;
    AVSampleFormat chosenSampleFmt = AV_SAMPLE_FMT_FLTP;

    for (const char* name : aacCandidates) {
        const AVCodec* cand = avcodec_find_encoder_by_name(name);
        if (cand == nullptr) {
            continue;
        }

        const void* rawFmts = nullptr;
        int numFmts = 0;
        AVSampleFormat fmtToUse = AV_SAMPLE_FMT_FLTP;
        if (avcodec_get_supported_config(
                nullptr, cand, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &rawFmts, &numFmts) >= 0 &&
            rawFmts != nullptr && numFmts > 0) {
            const auto* fmts = static_cast<const AVSampleFormat*>(rawFmts);
            fmtToUse = fmts[0];
        } else if (std::strcmp(name, "aac_mf") == 0) {
            fmtToUse = AV_SAMPLE_FMT_S16;
        }

        ffmpeg::CodecContextPtr ctx(avcodec_alloc_context3(cand));
        if (!ctx) {
            continue;
        }
        av_channel_layout_default(&ctx->ch_layout, outChannels);
        ctx->sample_rate = outRate;
        ctx->sample_fmt = fmtToUse;
        ctx->bit_rate = 128000;
        ctx->time_base = AVRational{1, outRate};
        if ((outFmt->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
            ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        if (avcodec_open2(ctx.get(), cand, nullptr) == 0) {
            encCodec = cand;
            encCtx = std::move(ctx);
            chosenSampleFmt = fmtToUse;
            break;
        }
    }

    if (!encCtx || encCodec == nullptr) {
        return false;
    }

    AVStream* outSt = avformat_new_stream(outFmt, nullptr);
    if (outSt == nullptr || avcodec_parameters_from_context(outSt->codecpar, encCtx.get()) < 0) {
        return false;
    }
    outSt->time_base = encCtx->time_base;

    SwrContext* rawSwr = nullptr;
    if (swr_alloc_set_opts2(&rawSwr,
                            &encCtx->ch_layout,
                            chosenSampleFmt,
                            outRate,
                            &decCtx->ch_layout,
                            decCtx->sample_fmt,
                            decCtx->sample_rate,
                            0,
                            nullptr) < 0 ||
        rawSwr == nullptr) {
        return false;
    }
    ffmpeg::SwrContextPtr swr(rawSwr);
    if (swr_init(swr.get()) < 0) {
        return false;
    }

    const int frameSz = (encCtx->frame_size > 0) ? encCtx->frame_size : 1024;
    ffmpeg::AudioFifoPtr fifo(av_audio_fifo_alloc(chosenSampleFmt, outChannels, frameSz * 4));
    if (!fifo) {
        return false;
    }

    audio.active = true;
    audio.streamCopy = false;
    audio.outStream = outSt;
    audio.codecLabel = encCodec->name;
    audio.decCtx = std::move(decCtx);
    audio.encCtx = std::move(encCtx);
    audio.swrCtx = std::move(swr);
    audio.fifo = std::move(fifo);
    audio.encSampleFmt = chosenSampleFmt;
    audio.channels = outChannels;
    audio.sampleRate = outRate;
    audio.frameSize = frameSz;
    audio.nextAudioPts = 0;
    return true;
}

[[nodiscard]] bool drainEncoderPackets(
    AVFormatContext* outFmt,
    AVCodecContext* encCtx,
    AVStream* outStream,
    AVPacket* pkt,
    std::unordered_map<std::int64_t, std::int64_t>* ptsDurationMap = nullptr,
    std::int64_t fallbackDurationTicks = 0) {
    for (;;) {
        const int rc = avcodec_receive_packet(encCtx, pkt);
        if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
            return true;
        }
        if (rc < 0) {
            return false;
        }
        if (ptsDurationMap != nullptr && pkt->duration <= 0) {
            if (const auto it = ptsDurationMap->find(pkt->pts); it != ptsDurationMap->end()) {
                pkt->duration = it->second;
                ptsDurationMap->erase(it);
            } else if (fallbackDurationTicks > 0) {
                pkt->duration = fallbackDurationTicks;
            }
        }
        av_packet_rescale_ts(pkt, encCtx->time_base, outStream->time_base);
        pkt->stream_index = outStream->index;
        pkt->pos = -1;
        if (av_interleaved_write_frame(outFmt, pkt) < 0) {
            return false;
        }
    }
}

[[nodiscard]] bool pushAudioSamplesToFifoAndEncode(AVFormatContext* outFmt,
                                                   AudioTranscoder& audio,
                                                   const AVFrame* decodedFrame,
                                                   bool flush,
                                                   AVPacket* sharedPkt) {
    if (decodedFrame != nullptr || flush) {
        const std::int64_t delay = swr_get_delay(audio.swrCtx.get(), audio.decCtx->sample_rate);
        const int inCount = (decodedFrame != nullptr) ? decodedFrame->nb_samples : 0;
        const int maxOut = static_cast<int>(av_rescale_rnd(
            delay + inCount, audio.sampleRate, audio.decCtx->sample_rate, AV_ROUND_UP)) + 32;

        if (maxOut > 0) {
            ffmpeg::FramePtr converted = ffmpeg::makeFrame();
            converted->format = audio.encSampleFmt;
            av_channel_layout_default(&converted->ch_layout, audio.channels);
            converted->sample_rate = audio.sampleRate;
            converted->nb_samples = maxOut;
            if (av_frame_get_buffer(converted.get(), 0) < 0) {
                return false;
            }

            const std::uint8_t** inData =
                (decodedFrame != nullptr)
                    ? const_cast<const std::uint8_t**>(decodedFrame->extended_data)
                    : nullptr;
            const int convertedSamples =
                swr_convert(audio.swrCtx.get(), converted->extended_data, maxOut, inData, inCount);
            if (convertedSamples < 0) {
                return false;
            }
            if (convertedSamples > 0) {
                if (av_audio_fifo_realloc(
                        audio.fifo.get(),
                        av_audio_fifo_size(audio.fifo.get()) + convertedSamples) < 0) {
                    return false;
                }
                if (av_audio_fifo_write(audio.fifo.get(),
                                        reinterpret_cast<void**>(converted->extended_data),
                                        convertedSamples) < convertedSamples) {
                    return false;
                }
            }
        }
    }

    while (av_audio_fifo_size(audio.fifo.get()) >= audio.frameSize ||
           (flush && av_audio_fifo_size(audio.fifo.get()) > 0)) {
        const int avail = av_audio_fifo_size(audio.fifo.get());
        const bool supportsSmallLast =
            (audio.encCtx->codec->capabilities & AV_CODEC_CAP_SMALL_LAST_FRAME) != 0;
        const int chunk = std::min(avail, audio.frameSize);
        const int allocSamples = (!supportsSmallLast && chunk < audio.frameSize) ? audio.frameSize : chunk;

        ffmpeg::FramePtr encFrame = ffmpeg::makeFrame();
        encFrame->format = audio.encSampleFmt;
        av_channel_layout_default(&encFrame->ch_layout, audio.channels);
        encFrame->sample_rate = audio.sampleRate;
        encFrame->nb_samples = allocSamples;
        if (av_frame_get_buffer(encFrame.get(), 0) < 0) {
            return false;
        }
        if (allocSamples > chunk) {
            av_samples_set_silence(
                encFrame->extended_data, 0, allocSamples, audio.channels, audio.encSampleFmt);
        }
        if (av_audio_fifo_read(
                audio.fifo.get(), reinterpret_cast<void**>(encFrame->extended_data), chunk) < chunk) {
            return false;
        }
        encFrame->pts = audio.nextAudioPts;
        audio.nextAudioPts += chunk;

        if (avcodec_send_frame(audio.encCtx.get(), encFrame.get()) < 0 ||
            !drainEncoderPackets(outFmt, audio.encCtx.get(), audio.outStream, sharedPkt)) {
            return false;
        }
    }

    if (flush) {
        (void)avcodec_send_frame(audio.encCtx.get(), nullptr);
        if (!drainEncoderPackets(outFmt, audio.encCtx.get(), audio.outStream, sharedPkt)) {
            return false;
        }
    }
    return true;
}

} // namespace

ProxyGenerator::ProxyGenerator(std::shared_ptr<ProxyDiskCache> diskCache)
    : diskCache_(std::move(diskCache)),
      workerThread_([this](std::stop_token st) { workerLoop(std::move(st)); }) {}

ProxyGenerator::~ProxyGenerator() {
    workerThread_.request_stop();
    cancelAllJobs();
    stateCv_.notify_all();
}

std::pair<std::uint32_t, std::uint32_t> ProxyGenerator::computeTargetDimensions(
    std::uint32_t srcWidth,
    std::uint32_t srcHeight,
    std::uint32_t maxHeight) noexcept {
    if (srcWidth == 0 || srcHeight == 0) {
        return {0, 0};
    }

    const std::uint32_t clampedMaxH = std::max<std::uint32_t>(2, maxHeight & ~1U);
    if (srcHeight <= clampedMaxH) {
        // Never upscale sources already at or below target height; enforce even NV12 dimensions
        return {
            std::max<std::uint32_t>(2, srcWidth & ~1U),
            std::max<std::uint32_t>(2, srcHeight & ~1U),
        };
    }

    const double aspect = static_cast<double>(srcWidth) / static_cast<double>(srcHeight);
    const std::uint32_t dstH = clampedMaxH;
    const std::uint32_t dstW = roundToEvenAtLeast2(static_cast<double>(dstH) * aspect);
    return {dstW, dstH};
}

std::uint64_t ProxyGenerator::enqueueJob(const core::AssetId& assetId,
                                         const std::filesystem::path& sourcePath,
                                         const ProxyJobOptions& options,
                                         ProxyProgressCallback onProgress,
                                         ProxyCompletionCallback onComplete) {
    std::uint64_t jobId = 0;
    {
        std::scoped_lock lock(mutex_);
        jobId = nextJobId_++;
        std::stop_source stopSrc;
        activeStopSources_.emplace(jobId, stopSrc);
        queue_.push_back(QueuedJob{
            jobId,
            assetId,
            sourcePath,
            options,
            std::move(stopSrc),
            std::move(onProgress),
            std::move(onComplete),
        });
    }
    stateCv_.notify_all();
    return jobId;
}

core::Result<ProxyJobResult> ProxyGenerator::generateBlocking(
    const core::AssetId& assetId,
    const std::filesystem::path& sourcePath,
    const ProxyJobOptions& options,
    const ProxyProgressCallback& onProgress,
    std::stop_token externalStop) {
    return executeTranscode(0, assetId, sourcePath, options, onProgress, externalStop, {});
}

void ProxyGenerator::cancelJob(std::uint64_t jobId) {
    {
        std::scoped_lock lock(mutex_);
        if (const auto it = activeStopSources_.find(jobId); it != activeStopSources_.end()) {
            it->second.request_stop();
            activeStopSources_.erase(it);
        }
        queue_.erase(
            std::remove_if(queue_.begin(),
                           queue_.end(),
                           [jobId](const QueuedJob& j) noexcept { return j.jobId == jobId; }),
            queue_.end());
    }
    stateCv_.notify_all();
}

void ProxyGenerator::cancelAllJobs() {
    {
        std::scoped_lock lock(mutex_);
        for (auto& [_, src] : activeStopSources_) {
            src.request_stop();
        }
        activeStopSources_.clear();
        for (auto& job : queue_) {
            job.stopSource.request_stop();
        }
        queue_.clear();
    }
    stateCv_.notify_all();
}

void ProxyGenerator::setPlaybackActive(bool active) {
    {
        std::scoped_lock lock(mutex_);
        playbackActive_.store(active, std::memory_order_release);
    }
    stateCv_.notify_all();
}

bool ProxyGenerator::waitIfPlaybackActiveOrCancelled(std::stop_token jobStop,
                                                     std::stop_token workerStop) {
    if (jobStop.stop_requested() || workerStop.stop_requested()) {
        return false;
    }
    if (!playbackActive_.load(std::memory_order_acquire)) {
        return true;
    }

    std::unique_lock lock(mutex_);
    if (!playbackActive_.load(std::memory_order_relaxed)) {
        return !jobStop.stop_requested() && !workerStop.stop_requested();
    }

    workerPausedForPlayback_.store(true, std::memory_order_release);
    playbackPauseCount_.fetch_add(1, std::memory_order_relaxed);
    stateCv_.notify_all();

    stateCv_.wait(lock, [&]() {
        return !playbackActive_.load(std::memory_order_relaxed) || jobStop.stop_requested() ||
               workerStop.stop_requested();
    });

    workerPausedForPlayback_.store(false, std::memory_order_release);
    return !jobStop.stop_requested() && !workerStop.stop_requested();
}

void ProxyGenerator::workerLoop(std::stop_token workerStop) {
#ifdef _WIN32
    (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif

    while (!workerStop.stop_requested()) {
        std::optional<QueuedJob> job;
        {
            std::unique_lock lock(mutex_);
            stateCv_.wait(lock, [&]() {
                return workerStop.stop_requested() || !queue_.empty();
            });
            if (workerStop.stop_requested()) {
                return;
            }
            if (queue_.empty()) {
                continue;
            }
            job = std::move(queue_.front());
            queue_.pop_front();
        }

        const std::stop_token jobToken = job->stopSource.get_token();
        if (!jobToken.stop_requested() && !workerStop.stop_requested()) {
            auto result = executeTranscode(job->jobId,
                                           job->assetId,
                                           job->sourcePath,
                                           job->options,
                                           job->onProgress,
                                           jobToken,
                                           workerStop);
            if (job->onComplete && !workerStop.stop_requested()) {
                job->onComplete(job->jobId, std::move(result));
            }
        }

        {
            std::scoped_lock lock(mutex_);
            activeStopSources_.erase(job->jobId);
        }
    }
}

core::Result<ProxyJobResult> ProxyGenerator::executeTranscode(
    std::uint64_t jobId,
    const core::AssetId& assetId,
    const std::filesystem::path& sourcePath,
    const ProxyJobOptions& options,
    const ProxyProgressCallback& onProgress,
    std::stop_token jobStop,
    std::stop_token workerStop) {
    const auto tStart = std::chrono::steady_clock::now();

    if (!diskCache_) {
        return core::Err(core::ErrorCode::InvalidState, "ProxyDiskCache is null");
    }
    if (!waitIfPlaybackActiveOrCancelled(jobStop, workerStop)) {
        return core::Err(core::ErrorCode::InvalidState, "Proxy generation cancelled");
    }

    const auto sigRes = ProxyDiskCache::readSourceSignature(sourcePath);
    if (!sigRes) {
        return core::Err(sigRes.error().code, sigRes.error().message);
    }
    const SourceFileSignature& sourceSig = sigRes.value();
    const std::string cacheKey = ProxyDiskCache::computeCacheKey(sourceSig, options.profile);

    if (options.reuseCachedProxyIfValid) {
        if (const auto cached = diskCache_->lookupValidProxy(sourcePath, options.profile);
            cached.has_value()) {
            ProxyJobResult res;
            res.assetId = assetId;
            res.proxyPath = *cached;
            res.cacheKey = cacheKey;
            res.reusedExistingCache = true;
            if (const auto probed = MediaProber::probeFile(*cached);
                probed && probed->asset.video.has_value()) {
                res.width = probed->asset.video->width;
                res.height = probed->asset.video->height;
                res.videoEncoderName = probed->asset.video->codecName;
            }
            if (onProgress) {
                onProgress(jobId, 1.0);
            }
            return res;
        }
    }

    const std::string inUrl = ffmpeg::pathToUtf8Url(sourcePath);
    AVFormatContext* rawIn = nullptr;
    if (const int rc = avformat_open_input(&rawIn, inUrl.c_str(), nullptr, nullptr); rc < 0) {
        return core::Err(core::ErrorCode::IoError,
                         "Failed to open source media for proxy: " + ffmpeg::errorToString(rc));
    }
    ffmpeg::FormatInputPtr inFmt(rawIn);

    if (const int rc = avformat_find_stream_info(inFmt.get(), nullptr); rc < 0) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Failed to read source stream info: " + ffmpeg::errorToString(rc));
    }

    const AVCodec* vDecCodec = nullptr;
    const int vStreamIdx =
        av_find_best_stream(inFmt.get(), AVMEDIA_TYPE_VIDEO, -1, -1, &vDecCodec, 0);
    if (vStreamIdx < 0 || vDecCodec == nullptr) {
        return core::Err(core::ErrorCode::NotFound, "Source file has no decodable video stream");
    }
    AVStream* inVideoStream = inFmt->streams[vStreamIdx];
    const auto srcW = static_cast<std::uint32_t>(std::max(0, inVideoStream->codecpar->width));
    const auto srcH = static_cast<std::uint32_t>(std::max(0, inVideoStream->codecpar->height));
    if (srcW == 0 || srcH == 0) {
        return core::Err(core::ErrorCode::InvalidArgument, "Invalid source video dimensions");
    }

    if (options.skipIfAtOrBelowTargetHeight && srcH <= options.profile.maxHeight) {
        ProxyJobResult skipped;
        skipped.assetId = assetId;
        skipped.cacheKey = cacheKey;
        skipped.width = srcW;
        skipped.height = srcH;
        skipped.skippedNotNeeded = true;
        if (onProgress) {
            onProgress(jobId, 1.0);
        }
        return skipped;
    }

    const auto [dstW, dstH] = computeTargetDimensions(srcW, srcH, options.profile.maxHeight);

    ffmpeg::CodecContextPtr vDecCtx(avcodec_alloc_context3(vDecCodec));
    if (!vDecCtx || avcodec_parameters_to_context(vDecCtx.get(), inVideoStream->codecpar) < 0) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to configure source video decoder");
    }
    vDecCtx->thread_count = 2;
    if (const int rc = avcodec_open2(vDecCtx.get(), vDecCodec, nullptr); rc < 0) {
        return core::Err(core::ErrorCode::InvalidState,
                         "Failed to open source video decoder: " + ffmpeg::errorToString(rc));
    }

    // Declare `tempGuard` BEFORE `outFmt` so `outFmt` closes its Windows file handle first!
    const std::filesystem::path tempPath =
        diskCache_->makeTempPath(cacheKey, options.profile.containerExt);
    TempFileGuard tempGuard(tempPath);

    const std::string tempUrl = ffmpeg::pathToUtf8Url(tempPath);
    const char* containerFmtName =
        (options.profile.containerExt == ".mkv") ? "matroska" : "mp4";

    AVFormatContext* rawOut = nullptr;
    if (avformat_alloc_output_context2(&rawOut, nullptr, containerFmtName, tempUrl.c_str()) < 0 ||
        rawOut == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to allocate proxy output muxer");
    }
    ffmpeg::FormatOutputPtr outFmt(rawOut);

    AVRational encFps = (inVideoStream->avg_frame_rate.num > 0 && inVideoStream->avg_frame_rate.den > 0)
                            ? inVideoStream->avg_frame_rate
                            : inVideoStream->r_frame_rate;
    if (encFps.num <= 0 || encFps.den <= 0) {
        encFps = AVRational{30, 1};
    }

    AVRational encTb = inVideoStream->time_base;
    if (encTb.num <= 0 || encTb.den <= 0) {
        encTb = AVRational{encFps.den, encFps.num};
    }

    const ExplicitProxyColorSignaling proxyColor = determineProxyColorSignaling(
        inVideoStream->codecpar, static_cast<int>(srcW), static_cast<int>(srcH));

    auto openedVEnc = openProxyVideoEncoder(options.encoderPref,
                                            static_cast<int>(dstW),
                                            static_cast<int>(dstH),
                                            encTb,
                                            encFps,
                                            options.profile,
                                            proxyColor,
                                            outFmt->oformat->flags);
    if (!openedVEnc.has_value()) {
        return core::Err(core::ErrorCode::NotFound,
                         "No compatible LGPL/OS H.264 proxy encoder available (tried qsv/amf/mf)");
    }

    AVStream* outVideoStream = avformat_new_stream(outFmt.get(), nullptr);
    if (outVideoStream == nullptr ||
        avcodec_parameters_from_context(outVideoStream->codecpar, openedVEnc->ctx.get()) < 0) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to initialize proxy video stream");
    }
    outVideoStream->codecpar->color_primaries = proxyColor.primaries;
    outVideoStream->codecpar->color_trc = proxyColor.trc;
    outVideoStream->codecpar->color_space = proxyColor.space;
    outVideoStream->codecpar->color_range = proxyColor.range;
    outVideoStream->time_base = openedVEnc->ctx->time_base;
    outVideoStream->avg_frame_rate = inVideoStream->avg_frame_rate;
    outVideoStream->r_frame_rate = inVideoStream->r_frame_rate;

    // Preserve display-matrix rotation side data if present on source stream
    if (const AVPacketSideData* rotSd = av_packet_side_data_get(
            inVideoStream->codecpar->coded_side_data,
            inVideoStream->codecpar->nb_coded_side_data,
            AV_PKT_DATA_DISPLAYMATRIX);
        rotSd != nullptr && rotSd->size >= 9 * sizeof(std::int32_t)) {
        if (AVPacketSideData* dstSd = av_packet_side_data_new(
                &outVideoStream->codecpar->coded_side_data,
                &outVideoStream->codecpar->nb_coded_side_data,
                AV_PKT_DATA_DISPLAYMATRIX,
                rotSd->size,
                0);
            dstSd != nullptr) {
            std::memcpy(dstSd->data, rotSd->data, rotSd->size);
        }
    }

    AudioTranscoder audio;
    if (!initAudioPipeline(inFmt.get(), outFmt.get(), audio)) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to initialize proxy audio pipeline");
    }

    if ((outFmt->oformat->flags & AVFMT_NOFILE) == 0) {
        if (const int rc = avio_open(&outFmt->pb, tempUrl.c_str(), AVIO_FLAG_WRITE); rc < 0) {
            return core::Err(core::ErrorCode::IoError,
                             "Failed to open temp proxy file for writing: " +
                                 ffmpeg::errorToString(rc));
        }
    }
    if (const int rc = avformat_write_header(outFmt.get(), nullptr); rc < 0) {
        return core::Err(core::ErrorCode::IoError,
                         "Failed to write proxy container header: " + ffmpeg::errorToString(rc));
    }

    const std::int64_t nominalFrameDurTicks = std::max<std::int64_t>(
        1,
        av_rescale_q(1,
                     AVRational{encFps.den, encFps.num},
                     openedVEnc->ctx->time_base));

    const double totalDurationSec =
        (inFmt->duration > 0)
            ? (static_cast<double>(inFmt->duration) / static_cast<double>(AV_TIME_BASE))
            : 0.0;

    ffmpeg::SwsContextPtr sws;
    int swsSrcW = 0;
    int swsSrcH = 0;
    AVPixelFormat swsSrcFmt = AV_PIX_FMT_NONE;

    ffmpeg::FramePtr encVideoFrame = ffmpeg::makeFrame();
    encVideoFrame->format = openedVEnc->pixFmt;
    encVideoFrame->width = static_cast<int>(dstW);
    encVideoFrame->height = static_cast<int>(dstH);
    encVideoFrame->color_primaries = proxyColor.primaries;
    encVideoFrame->color_trc = proxyColor.trc;
    encVideoFrame->colorspace = proxyColor.space;
    encVideoFrame->color_range = proxyColor.range;
    if (av_frame_get_buffer(encVideoFrame.get(), 32) < 0) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to allocate proxy encoder frame");
    }

    ffmpeg::PacketPtr inPkt = ffmpeg::makePacket();
    ffmpeg::PacketPtr outPkt = ffmpeg::makePacket();
    ffmpeg::FramePtr decFrame = ffmpeg::makeFrame();

    std::unordered_map<std::int64_t, std::int64_t> submittedPtsDurations;
    std::int64_t lastVideoPts = AV_NOPTS_VALUE;
    std::uint64_t encodedVideoFrames = 0;

    auto processDecodedVideoFrame = [&](const AVFrame* srcFrame) -> bool {
        if (!waitIfPlaybackActiveOrCancelled(jobStop, workerStop)) {
            return false;
        }
        const auto inFmtPix = static_cast<AVPixelFormat>(srcFrame->format);
        if (!sws || swsSrcW != srcFrame->width || swsSrcH != srcFrame->height ||
            swsSrcFmt != inFmtPix) {
            swsSrcW = srcFrame->width;
            swsSrcH = srcFrame->height;
            swsSrcFmt = inFmtPix;
            sws.reset(sws_getContext(srcFrame->width,
                                     srcFrame->height,
                                     inFmtPix,
                                     static_cast<int>(dstW),
                                     static_cast<int>(dstH),
                                     openedVEnc->pixFmt,
                                     SWS_BILINEAR,
                                     nullptr,
                                     nullptr,
                                     nullptr));
            if (!sws) {
                return false;
            }
            const AVPixFmtDescriptor* srcDesc = av_pix_fmt_desc_get(inFmtPix);
            const bool isRgbOrJpeg =
                (srcDesc != nullptr && (srcDesc->flags & AV_PIX_FMT_FLAG_RGB) != 0) ||
                inFmtPix == AV_PIX_FMT_YUVJ420P || inFmtPix == AV_PIX_FMT_YUVJ422P ||
                inFmtPix == AV_PIX_FMT_YUVJ444P || inFmtPix == AV_PIX_FMT_YUVJ440P;
            const AVColorRange effSrcRange =
                (srcFrame->color_range != AVCOL_RANGE_UNSPECIFIED)
                    ? srcFrame->color_range
                    : inVideoStream->codecpar->color_range;
            const bool srcFull = isRgbOrJpeg || (effSrcRange == AVCOL_RANGE_JPEG);
            const AVColorSpace effSrcSpace =
                (srcFrame->colorspace != AVCOL_SPC_UNSPECIFIED)
                    ? srcFrame->colorspace
                    : inVideoStream->codecpar->color_space;
            const int srcTable = selectSwsColorTable(effSrcSpace, srcFrame->width, srcFrame->height);
            // Preserves raw log code values without converting log->Rec.709 in the proxy (so proxies
            // are never double-converted and clip overrides/exposure/compare remain live), while
            // normalizing Full->Limited YUV range and stamping explicit BT.709/BT.2020 signaling.
            configureProxyRangeSws(sws.get(), srcTable, srcFull, proxyColor.swsTable, /*dstFullRange=*/false);
        }

        if (av_frame_make_writable(encVideoFrame.get()) < 0) {
            return false;
        }
        if (sws_scale(sws.get(),
                      srcFrame->data,
                      srcFrame->linesize,
                      0,
                      srcFrame->height,
                      encVideoFrame->data,
                      encVideoFrame->linesize) <= 0) {
            return false;
        }

        std::int64_t rawPts = (srcFrame->best_effort_timestamp != AV_NOPTS_VALUE)
                                  ? srcFrame->best_effort_timestamp
                                  : srcFrame->pts;
        std::int64_t encPts =
            (rawPts != AV_NOPTS_VALUE)
                ? av_rescale_q(rawPts, inVideoStream->time_base, openedVEnc->ctx->time_base)
                : ((lastVideoPts == AV_NOPTS_VALUE) ? 0 : (lastVideoPts + nominalFrameDurTicks));
        if (lastVideoPts != AV_NOPTS_VALUE && encPts <= lastVideoPts) {
            encPts = lastVideoPts + 1;
        }
        lastVideoPts = encPts;

        std::int64_t encDur =
            (srcFrame->duration > 0)
                ? av_rescale_q(
                      srcFrame->duration, inVideoStream->time_base, openedVEnc->ctx->time_base)
                : nominalFrameDurTicks;
        if (encDur <= 0) {
            encDur = nominalFrameDurTicks;
        }

        encVideoFrame->pts = encPts;
        encVideoFrame->duration = encDur;
        submittedPtsDurations[encPts] = encDur;

        if (avcodec_send_frame(openedVEnc->ctx.get(), encVideoFrame.get()) < 0) {
            return false;
        }
        if (!drainEncoderPackets(outFmt.get(),
                                 openedVEnc->ctx.get(),
                                 outVideoStream,
                                 outPkt.get(),
                                 &submittedPtsDurations,
                                 nominalFrameDurTicks)) {
            return false;
        }

        ++encodedVideoFrames;
        if (onProgress && totalDurationSec > 0.0) {
            const double curSec =
                static_cast<double>(encPts) * av_q2d(openedVEnc->ctx->time_base);
            onProgress(jobId, std::clamp(curSec / totalDurationSec, 0.0, 0.98));
        }
        return true;
    };

    while (av_read_frame(inFmt.get(), inPkt.get()) >= 0) {
        if (!waitIfPlaybackActiveOrCancelled(jobStop, workerStop)) {
            av_packet_unref(inPkt.get());
            return core::Err(core::ErrorCode::InvalidState, "Proxy generation cancelled");
        }

        if (inPkt->stream_index == vStreamIdx) {
            if (avcodec_send_packet(vDecCtx.get(), inPkt.get()) < 0) {
                av_packet_unref(inPkt.get());
                return core::Err(core::ErrorCode::InvalidState, "Video decode error during proxy");
            }
            for (;;) {
                const int rc = avcodec_receive_frame(vDecCtx.get(), decFrame.get());
                if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
                    break;
                }
                if (rc < 0 || !processDecodedVideoFrame(decFrame.get())) {
                    av_packet_unref(inPkt.get());
                    if (jobStop.stop_requested() || workerStop.stop_requested()) {
                        return core::Err(core::ErrorCode::InvalidState,
                                         "Proxy generation cancelled");
                    }
                    return core::Err(core::ErrorCode::InvalidState,
                                     "Video transcode error during proxy");
                }
                av_frame_unref(decFrame.get());
            }
        } else if (audio.active && inPkt->stream_index == audio.inStreamIndex) {
            if (audio.streamCopy) {
                av_packet_rescale_ts(
                    inPkt.get(), audio.inStream->time_base, audio.outStream->time_base);
                inPkt->stream_index = audio.outStream->index;
                inPkt->pos = -1;
                if (av_interleaved_write_frame(outFmt.get(), inPkt.get()) < 0) {
                    av_packet_unref(inPkt.get());
                    return core::Err(core::ErrorCode::IoError, "Audio stream-copy mux failed");
                }
            } else {
                if (avcodec_send_packet(audio.decCtx.get(), inPkt.get()) >= 0) {
                    for (;;) {
                        const int rc = avcodec_receive_frame(audio.decCtx.get(), decFrame.get());
                        if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
                            break;
                        }
                        if (rc < 0 || !pushAudioSamplesToFifoAndEncode(
                                          outFmt.get(), audio, decFrame.get(), false, outPkt.get())) {
                            av_packet_unref(inPkt.get());
                            return core::Err(core::ErrorCode::InvalidState,
                                             "Audio transcode error during proxy");
                        }
                        av_frame_unref(decFrame.get());
                    }
                }
            }
        }
        av_packet_unref(inPkt.get());
    }

    if (!waitIfPlaybackActiveOrCancelled(jobStop, workerStop)) {
        return core::Err(core::ErrorCode::InvalidState, "Proxy generation cancelled");
    }

    // Flush video decoder & encoder
    (void)avcodec_send_packet(vDecCtx.get(), nullptr);
    while (avcodec_receive_frame(vDecCtx.get(), decFrame.get()) >= 0) {
        if (!processDecodedVideoFrame(decFrame.get())) {
            if (jobStop.stop_requested() || workerStop.stop_requested()) {
                return core::Err(core::ErrorCode::InvalidState, "Proxy generation cancelled");
            }
            return core::Err(core::ErrorCode::InvalidState, "Video flush error during proxy");
        }
        av_frame_unref(decFrame.get());
    }

    (void)avcodec_send_frame(openedVEnc->ctx.get(), nullptr);
    if (!drainEncoderPackets(outFmt.get(),
                             openedVEnc->ctx.get(),
                             outVideoStream,
                             outPkt.get(),
                             &submittedPtsDurations,
                             nominalFrameDurTicks)) {
        return core::Err(core::ErrorCode::InvalidState, "Video encoder flush failed during proxy");
    }

    // Flush audio decoder & encoder
    if (audio.active && !audio.streamCopy) {
        (void)avcodec_send_packet(audio.decCtx.get(), nullptr);
        while (avcodec_receive_frame(audio.decCtx.get(), decFrame.get()) >= 0) {
            if (!pushAudioSamplesToFifoAndEncode(
                    outFmt.get(), audio, decFrame.get(), false, outPkt.get())) {
                return core::Err(core::ErrorCode::InvalidState, "Audio flush error during proxy");
            }
            av_frame_unref(decFrame.get());
        }
        if (!pushAudioSamplesToFifoAndEncode(outFmt.get(), audio, nullptr, true, outPkt.get())) {
            return core::Err(core::ErrorCode::InvalidState, "Audio encoder flush failed");
        }
    }

    if (av_write_trailer(outFmt.get()) < 0) {
        return core::Err(core::ErrorCode::IoError, "Failed to finalize proxy trailer");
    }

    // Close output file handle BEFORE atomic publish/delete on Windows!
    const std::string chosenVideoEncoder = openedVEnc->codec->name;
    outFmt.reset();

    if (jobStop.stop_requested() || workerStop.stop_requested()) {
        return core::Err(core::ErrorCode::InvalidState, "Proxy generation cancelled");
    }

    tempGuard.disarm();
    auto pubRes = diskCache_->publishTempFile(cacheKey, tempPath, sourceSig, options.profile);
    if (!pubRes) {
        return core::Err(pubRes.error().code, pubRes.error().message);
    }

    const auto tEnd = std::chrono::steady_clock::now();
    const double elapsedMs =
        std::chrono::duration<double, std::milli>(tEnd - tStart).count();

    if (onProgress) {
        onProgress(jobId, 1.0);
    }

    ProxyJobResult finalRes;
    finalRes.assetId = assetId;
    finalRes.proxyPath = std::move(pubRes.value());
    finalRes.cacheKey = cacheKey;
    finalRes.width = dstW;
    finalRes.height = dstH;
    finalRes.videoEncoderName = chosenVideoEncoder;
    finalRes.audioCodecName = audio.codecLabel;
    finalRes.encodedFrames = encodedVideoFrames;
    finalRes.elapsedMs = elapsedMs;
    return finalRes;
}

} // namespace cutpro::media
