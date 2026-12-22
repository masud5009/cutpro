#include <cutpro/export/pipeline/export_session.h>

#include <cutpro/ai/segmentation/alpha_matte_cache.h>
#include <cutpro/audio/mixer/multi_track_mixer.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/export/encoders/hw_sw_encoder_selector.h>
#include <cutpro/media/cache/frame_cache.h>
#include <cutpro/media/decode/decoder_pool.h>
#include <cutpro/media/proxy/media_source_resolver.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <system_error>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/mathematics.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace cutpro::export_engine {

namespace {

struct FormatOutDeleter {
    void operator()(AVFormatContext* ctx) const noexcept {
        if (ctx != nullptr) {
            if (ctx->oformat != nullptr && (ctx->oformat->flags & AVFMT_NOFILE) == 0 &&
                ctx->pb != nullptr) {
                avio_closep(&ctx->pb);
            }
            avformat_free_context(ctx);
        }
    }
};

struct SwsDeleter {
    void operator()(SwsContext* ctx) const noexcept {
        if (ctx != nullptr) {
            sws_freeContext(ctx);
        }
    }
};

struct SwrDeleter {
    void operator()(SwrContext* ctx) const noexcept {
        if (ctx != nullptr) {
            swr_free(&ctx);
        }
    }
};

struct AudioFifoDeleter {
    void operator()(AVAudioFifo* fifo) const noexcept {
        if (fifo != nullptr) {
            av_audio_fifo_free(fifo);
        }
    }
};

struct AvFrameDeleter {
    void operator()(AVFrame* f) const noexcept {
        if (f != nullptr) {
            av_frame_free(&f);
        }
    }
};

struct AvPacketDeleter {
    void operator()(AVPacket* p) const noexcept {
        if (p != nullptr) {
            av_packet_free(&p);
        }
    }
};

struct AvDictGuard {
    AVDictionary* dict = nullptr;
    ~AvDictGuard() {
        if (dict != nullptr) {
            av_dict_free(&dict);
        }
    }
};

using FormatOutputPtr = std::unique_ptr<AVFormatContext, FormatOutDeleter>;
using SwsContextPtr = std::unique_ptr<SwsContext, SwsDeleter>;
using SwrContextPtr = std::unique_ptr<SwrContext, SwrDeleter>;
using AudioFifoPtr = std::unique_ptr<AVAudioFifo, AudioFifoDeleter>;
using FramePtr = std::unique_ptr<AVFrame, AvFrameDeleter>;
using PacketPtr = std::unique_ptr<AVPacket, AvPacketDeleter>;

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

[[nodiscard]] std::string toUtf8Path(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    std::string out;
    out.reserve(u8.size());
    for (const char8_t c : u8) {
        out.push_back(static_cast<char>(c));
    }
    return out;
}

[[nodiscard]] std::string avErrorStr(int rc) {
    std::array<char, AV_ERROR_MAX_STRING_SIZE> buf{};
    av_strerror(rc, buf.data(), buf.size());
    return std::string(buf.data());
}

[[nodiscard]] const char* muxerFormatName(ExportContainer container) noexcept {
    switch (container) {
        case ExportContainer::Wav:
            return "wav";
        case ExportContainer::M4a:
            return "ipod";
        case ExportContainer::Mp4:
        default:
            return "mp4";
    }
}

[[nodiscard]] std::filesystem::path makeTempSiblingPath(const std::filesystem::path& outputPath) {
    static std::atomic<std::uint64_t> sCounter{1};
    const auto id = sCounter.fetch_add(1, std::memory_order_relaxed);
    const std::string suffix = ".tmp." + std::to_string(id);
    std::u8string u8 = outputPath.u8string();
    u8.append(suffix.begin(), suffix.end());
    return std::filesystem::path(u8);
}

[[nodiscard]] bool atomicMoveReplace(const std::filesystem::path& tempPath,
                                     const std::filesystem::path& finalPath) noexcept {
#ifdef _WIN32
    return MoveFileExW(tempPath.c_str(),
                       finalPath.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::error_code ec;
    std::filesystem::rename(tempPath, finalPath, ec);
    return !ec;
#endif
}

[[nodiscard]] int selectSwsMatrixTable(core::MatrixCoefficients m) noexcept {
    switch (m) {
        case core::MatrixCoefficients::BT601:
            return SWS_CS_ITU601;
        case core::MatrixCoefficients::BT2020NCL:
            return SWS_CS_BT2020;
        case core::MatrixCoefficients::BT709:
        case core::MatrixCoefficients::IdentityRGB:
        default:
            return SWS_CS_ITU709;
    }
}

[[nodiscard]] bool drainPacketsToMuxer(AVFormatContext* outFmt,
                                       AVCodecContext* encCtx,
                                       AVStream* outStream,
                                       AVPacket* pkt,
                                       std::int64_t defaultPacketDurationTicks = 0) {
    for (;;) {
        const int rc = avcodec_receive_packet(encCtx, pkt);
        if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
            return true;
        }
        if (rc < 0) {
            return false;
        }
        if (pkt->duration <= 0 && defaultPacketDurationTicks > 0) {
            pkt->duration = defaultPacketDurationTicks;
        }
        av_packet_rescale_ts(pkt, encCtx->time_base, outStream->time_base);
        pkt->stream_index = outStream->index;
        pkt->pos = -1;
        if (av_interleaved_write_frame(outFmt, pkt) < 0) {
            return false;
        }
    }
}

} // namespace

ExportSession::~ExportSession() {
    cancel();
    wait();
}

void ExportSession::cancel() noexcept {
    if (worker_.joinable()) {
        worker_.request_stop();
    }
}

void ExportSession::wait() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool ExportSession::startAsync(std::shared_ptr<const core::SequenceSnapshot> snapshot,
                               ExportSettings settings,
                               ExportProgressCallback onProgress,
                               ExportCompletionCallback onComplete) {
    if (running_.exchange(true, std::memory_order_acq_rel)) {
        return false;
    }
    wait();

    worker_ = std::jthread([this,
                            snap = std::move(snapshot),
                            cfg = std::move(settings),
                            progCb = std::move(onProgress),
                            doneCb = std::move(onComplete)](std::stop_token st) mutable {
        core::Result<ExportResult> result =
            (snap != nullptr)
                ? ExportSession::run(*snap, cfg, progCb, st)
                : core::Err(core::ErrorCode::InvalidArgument, "Null SequenceSnapshot");
        running_.store(false, std::memory_order_release);
        if (doneCb) {
            doneCb(std::move(result));
        }
    });
    return true;
}

core::Result<ExportResult> ExportSession::run(const core::SequenceSnapshot& snapshot,
                                              const ExportSettings& settings,
                                              const ExportProgressCallback& onProgress,
                                              std::stop_token stopToken) {
    const auto tStart = std::chrono::steady_clock::now();
    auto elapsedSecNow = [&]() -> double {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - tStart).count();
    };

    if (settings.outputPath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Export outputPath is empty");
    }
    if (!settings.hasVideo() && !settings.hasAudio()) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "ExportSettings must enable at least video or audio");
    }
    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::InvalidState, "Export cancelled before start");
    }

    const core::Rational fps =
        (settings.frameRate.num > 0 && settings.frameRate.den > 0) ? settings.frameRate
                                                                   : snapshot.frameRate();
    const core::RationalTime exportStart = settings.exportRange.has_value()
                                               ? settings.exportRange->start()
                                               : core::RationalTime{0, fps};
    const core::RationalTime exportDuration = settings.exportRange.has_value()
                                                  ? settings.exportRange->duration()
                                                  : snapshot.totalDuration();
    if (!exportDuration.isValid() || exportDuration.isNegative() || exportDuration.isZero()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Export time range has zero duration");
    }

    const bool doVideo = settings.hasVideo();
    const bool doAudio = settings.hasAudio();

    const std::uint32_t outW =
        doVideo ? std::max<std::uint32_t>(2U, settings.width & ~1U) : 0U;
    const std::uint32_t outH =
        doVideo ? std::max<std::uint32_t>(2U, settings.height & ~1U) : 0U;
    const std::int64_t totalVideoFrames =
        doVideo ? std::max<std::int64_t>(1, exportDuration.toFrameIndex(fps, core::RoundingMode::Nearest))
                : 0;

    const std::uint32_t outSampleRate = std::max<std::uint32_t>(8000U, settings.sampleRate);
    const std::int64_t startAudioSample =
        exportStart.toSampleIndex(static_cast<std::int64_t>(outSampleRate), core::RoundingMode::Nearest);
    const std::int64_t totalAudioSamples =
        doAudio ? std::max<std::int64_t>(
                      1,
                      exportDuration.toSampleIndex(static_cast<std::int64_t>(outSampleRate),
                                                   core::RoundingMode::Nearest))
                : 0;

    if (onProgress) {
        onProgress(ExportProgress{ExportPhase::Initializing,
                                  0.0,
                                  0,
                                  static_cast<std::uint64_t>(totalVideoFrames),
                                  elapsedSecNow()});
    }

    std::error_code dirEc;
    if (const auto parent = settings.outputPath.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, dirEc);
    }

    // Mandatory Rule 3: Always resolve assets in `ResolveMode::Export`, bypassing proxies!
    media::MediaSourceResolver mediaResolver;
    bool allResolvedNonProxy = true;
    auto resolveOriginalMediaPath = [&](const core::MediaAsset& asset) -> std::filesystem::path {
        const auto resolved =
            mediaResolver.resolve(asset, media::ResolveMode::Export, /*proxiesEnabled=*/true);
        if (resolved.isProxy) {
            allResolvedNonProxy = false;
        }
        return resolved.path;
    };

    // Declare `tempGuard` BEFORE `outFmt` so Windows file handle closes prior to temp removal!
    const std::filesystem::path tempPath = makeTempSiblingPath(settings.outputPath);
    TempFileGuard tempGuard(tempPath);
    const std::string tempUrl = toUtf8Path(tempPath);

    AVFormatContext* rawOut = nullptr;
    if (avformat_alloc_output_context2(
            &rawOut, nullptr, muxerFormatName(settings.container), tempUrl.c_str()) < 0 ||
        rawOut == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to allocate export muxer context");
    }
    FormatOutputPtr outFmt(rawOut);

    // Optional video encoder & offscreen RHI compositor setup
    std::optional<SelectedVideoEncoder> videoEnc;
    AVStream* outVideoStream = nullptr;
    SwsContextPtr rgbaToYuvSws;
    FramePtr encVideoFrame;
    std::unique_ptr<render::RhiContext> rhiCtx;
    std::unique_ptr<render::TexturePool> texPool;
    std::unique_ptr<render::Compositor> compositor;
    std::unique_ptr<media::DecoderPool> decoderPool;
    std::unique_ptr<media::FrameCache> exportFrameCache;
    std::unique_ptr<ai::AlphaMatteCache> exportMatteCache;

    ExportSettings normalizedSettings = settings;
    normalizedSettings.width = outW;
    normalizedSettings.height = outH;
    normalizedSettings.frameRate = fps;
    normalizedSettings.sampleRate = outSampleRate;

    if (doVideo) {
        auto vEncRes =
            HwSwEncoderSelector::openVideoEncoder(normalizedSettings, outFmt->oformat->flags);
        if (!vEncRes) {
            return core::Err(vEncRes.error().code, vEncRes.error().message);
        }
        videoEnc = std::move(vEncRes.value());

        outVideoStream = avformat_new_stream(outFmt.get(), nullptr);
        if (outVideoStream == nullptr ||
            avcodec_parameters_from_context(outVideoStream->codecpar, videoEnc->context.get()) < 0) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to create export video stream");
        }
        HwSwEncoderSelector::applyColorSpaceToParameters(settings.colorSpace,
                                                         outVideoStream->codecpar);
        outVideoStream->time_base = videoEnc->context->time_base;
        outVideoStream->avg_frame_rate = videoEnc->context->framerate;
        outVideoStream->r_frame_rate = videoEnc->context->framerate;

        const auto dstPixFmt = static_cast<AVPixelFormat>(videoEnc->pixelFormat);
        rgbaToYuvSws.reset(sws_getContext(static_cast<int>(outW),
                                          static_cast<int>(outH),
                                          AV_PIX_FMT_RGBA,
                                          static_cast<int>(outW),
                                          static_cast<int>(outH),
                                          dstPixFmt,
                                          SWS_BILINEAR,
                                          nullptr,
                                          nullptr,
                                          nullptr));
        if (!rgbaToYuvSws) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to create RGBA->YUV SwsContext");
        }
        const int* csCoeffs = sws_getCoefficients(selectSwsMatrixTable(settings.colorSpace.matrix));
        const int dstFullFlag = (settings.colorSpace.range == core::ColorRange::Full) ? 1 : 0;
        (void)sws_setColorspaceDetails(
            rgbaToYuvSws.get(), csCoeffs, 1, csCoeffs, dstFullFlag, 0, 1 << 16, 1 << 16);

        encVideoFrame.reset(av_frame_alloc());
        encVideoFrame->format = dstPixFmt;
        encVideoFrame->width = static_cast<int>(outW);
        encVideoFrame->height = static_cast<int>(outH);
        encVideoFrame->color_primaries = outVideoStream->codecpar->color_primaries;
        encVideoFrame->color_trc = outVideoStream->codecpar->color_trc;
        encVideoFrame->colorspace = outVideoStream->codecpar->color_space;
        encVideoFrame->color_range = outVideoStream->codecpar->color_range;
        if (av_frame_get_buffer(encVideoFrame.get(), 32) < 0) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to allocate video encoder frame");
        }

        auto rhiRes = render::RhiContext::createOffscreen();
        if (!rhiRes) {
            return core::Err(rhiRes.error().code, rhiRes.error().message);
        }
        rhiCtx = std::move(rhiRes.value());
        texPool = std::make_unique<render::TexturePool>(rhiCtx->rhi(), 128ULL * 1024ULL * 1024ULL);
        compositor = std::make_unique<render::Compositor>(*rhiCtx, *texPool);
        decoderPool = std::make_unique<media::DecoderPool>(8);
        exportFrameCache = std::make_unique<media::FrameCache>(128ULL * 1024ULL * 1024ULL);
        exportMatteCache = std::make_unique<ai::AlphaMatteCache>(
            std::filesystem::path{}, 32ULL * 1024ULL * 1024ULL, 0ULL);
    }

    // Optional audio encoder & bounded-chunk offline mixer setup
    std::optional<SelectedAudioEncoder> audioEnc;
    AVStream* outAudioStream = nullptr;
    SwrContextPtr floatToEncSwr;
    AudioFifoPtr audioFifo;
    std::unique_ptr<audio::MultiTrackMixer> audioMixer;

    if (doAudio) {
        auto aEncRes =
            HwSwEncoderSelector::openAudioEncoder(normalizedSettings, outFmt->oformat->flags);
        if (!aEncRes) {
            return core::Err(aEncRes.error().code, aEncRes.error().message);
        }
        audioEnc = std::move(aEncRes.value());

        outAudioStream = avformat_new_stream(outFmt.get(), nullptr);
        if (outAudioStream == nullptr ||
            avcodec_parameters_from_context(outAudioStream->codecpar, audioEnc->context.get()) < 0) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to create export audio stream");
        }
        outAudioStream->time_base = audioEnc->context->time_base;

        AVChannelLayout stereoLayout{};
        av_channel_layout_default(&stereoLayout, 2);
        SwrContext* rawSwr = nullptr;
        const int swrRc = swr_alloc_set_opts2(&rawSwr,
                                              &audioEnc->context->ch_layout,
                                              static_cast<AVSampleFormat>(audioEnc->sampleFormat),
                                              static_cast<int>(outSampleRate),
                                              &stereoLayout,
                                              AV_SAMPLE_FMT_FLT,
                                              static_cast<int>(outSampleRate),
                                              0,
                                              nullptr);
        av_channel_layout_uninit(&stereoLayout);
        if (swrRc < 0 || rawSwr == nullptr) {
            return core::Err(core::ErrorCode::InvalidState,
                             "Failed to allocate export audio SwrContext");
        }
        floatToEncSwr.reset(rawSwr);
        if (swr_init(floatToEncSwr.get()) < 0) {
            return core::Err(core::ErrorCode::InvalidState,
                             "Failed to initialize export audio SwrContext");
        }

        audioFifo.reset(av_audio_fifo_alloc(static_cast<AVSampleFormat>(audioEnc->sampleFormat),
                                            2,
                                            audioEnc->frameSize * 8));
        if (!audioFifo) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to allocate export AVAudioFifo");
        }

        audioMixer = std::make_unique<audio::MultiTrackMixer>(12, resolveOriginalMediaPath);
    }

    if ((outFmt->oformat->flags & AVFMT_NOFILE) == 0) {
        if (const int rc = avio_open(&outFmt->pb, tempUrl.c_str(), AVIO_FLAG_WRITE); rc < 0) {
            return core::Err(core::ErrorCode::IoError,
                             "Failed to open export temp file: " + avErrorStr(rc));
        }
    }

    AvDictGuard muxDict;
    if (settings.fastStart &&
        (settings.container == ExportContainer::Mp4 || settings.container == ExportContainer::M4a)) {
        (void)av_dict_set(&muxDict.dict, "movflags", "+faststart", 0);
    }
    if (const int rc = avformat_write_header(outFmt.get(), &muxDict.dict); rc < 0) {
        return core::Err(core::ErrorCode::IoError,
                         "Failed to write export container header: " + avErrorStr(rc));
    }

    PacketPtr sharedPkt(av_packet_alloc());
    if (!sharedPkt) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to allocate export AVPacket");
    }

    // Bounded 4800-frame (100 ms) audio mix buffer so RAM stays completely flat!
    constexpr std::size_t kAudioMixChunkFrames = 4800;
    std::vector<float> mixedAudioInterleaved(kAudioMixChunkFrames * 2U, 0.0f);
    std::int64_t mixedAudioFramesSoFar = 0;
    std::int64_t nextAudioEncoderPts = 0;

    auto pumpNextAudioChunkAndEncode = [&](bool flushAudio) -> bool {
        if (!doAudio) {
            return true;
        }
        const auto encSampleFmt = static_cast<AVSampleFormat>(audioEnc->sampleFormat);

        if (mixedAudioFramesSoFar < totalAudioSamples) {
            const auto remaining =
                static_cast<std::size_t>(totalAudioSamples - mixedAudioFramesSoFar);
            const std::size_t pullFrames = std::min(kAudioMixChunkFrames, remaining);
            audioMixer->mixRange(snapshot,
                                 startAudioSample + mixedAudioFramesSoFar,
                                 pullFrames,
                                 outSampleRate,
                                 mixedAudioInterleaved.data());
            mixedAudioFramesSoFar += static_cast<std::int64_t>(pullFrames);

            FramePtr convFrame(av_frame_alloc());
            convFrame->format = encSampleFmt;
            av_channel_layout_default(&convFrame->ch_layout, 2);
            convFrame->sample_rate = static_cast<int>(outSampleRate);
            convFrame->nb_samples = static_cast<int>(pullFrames) + 32;
            if (av_frame_get_buffer(convFrame.get(), 0) < 0) {
                return false;
            }

            const std::uint8_t* inPtrs[8] = {
                reinterpret_cast<const std::uint8_t*>(mixedAudioInterleaved.data()),
                nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
            const int converted = swr_convert(floatToEncSwr.get(),
                                              convFrame->extended_data,
                                              convFrame->nb_samples,
                                              inPtrs,
                                              static_cast<int>(pullFrames));
            if (converted < 0) {
                return false;
            }
            if (converted > 0) {
                if (av_audio_fifo_realloc(
                        audioFifo.get(), av_audio_fifo_size(audioFifo.get()) + converted) < 0 ||
                    av_audio_fifo_write(audioFifo.get(),
                                        reinterpret_cast<void**>(convFrame->extended_data),
                                        converted) < converted) {
                    return false;
                }
            }
        } else if (flushAudio) {
            FramePtr tailFrame(av_frame_alloc());
            tailFrame->format = encSampleFmt;
            av_channel_layout_default(&tailFrame->ch_layout, 2);
            tailFrame->sample_rate = static_cast<int>(outSampleRate);
            tailFrame->nb_samples = 64;
            if (av_frame_get_buffer(tailFrame.get(), 0) == 0) {
                const int flushed = swr_convert(
                    floatToEncSwr.get(), tailFrame->extended_data, 64, nullptr, 0);
                if (flushed > 0) {
                    (void)av_audio_fifo_realloc(
                        audioFifo.get(), av_audio_fifo_size(audioFifo.get()) + flushed);
                    (void)av_audio_fifo_write(audioFifo.get(),
                                              reinterpret_cast<void**>(tailFrame->extended_data),
                                              flushed);
                }
            }
        }

        while (av_audio_fifo_size(audioFifo.get()) >= audioEnc->frameSize ||
               (flushAudio && mixedAudioFramesSoFar >= totalAudioSamples &&
                av_audio_fifo_size(audioFifo.get()) > 0)) {
            const int avail = av_audio_fifo_size(audioFifo.get());
            const int chunk = std::min(avail, audioEnc->frameSize);
            const bool supportsSmallLast =
                (audioEnc->codec->capabilities & AV_CODEC_CAP_SMALL_LAST_FRAME) != 0 ||
                audioEnc->codec->id == AV_CODEC_ID_PCM_S16LE;
            const int allocSamples =
                (!supportsSmallLast && chunk < audioEnc->frameSize) ? audioEnc->frameSize : chunk;

            FramePtr aFrame(av_frame_alloc());
            aFrame->format = encSampleFmt;
            av_channel_layout_default(&aFrame->ch_layout, 2);
            aFrame->sample_rate = static_cast<int>(outSampleRate);
            aFrame->nb_samples = allocSamples;
            if (av_frame_get_buffer(aFrame.get(), 0) < 0) {
                return false;
            }
            if (allocSamples > chunk) {
                av_samples_set_silence(
                    aFrame->extended_data, 0, allocSamples, 2, encSampleFmt);
            }
            if (av_audio_fifo_read(
                    audioFifo.get(), reinterpret_cast<void**>(aFrame->extended_data), chunk) <
                chunk) {
                return false;
            }
            aFrame->pts = nextAudioEncoderPts;
            nextAudioEncoderPts += chunk;

            if (avcodec_send_frame(audioEnc->context.get(), aFrame.get()) < 0 ||
                !drainPacketsToMuxer(
                    outFmt.get(), audioEnc->context.get(), outAudioStream, sharedPkt.get())) {
                return false;
            }
        }

        if (flushAudio && mixedAudioFramesSoFar >= totalAudioSamples) {
            (void)avcodec_send_frame(audioEnc->context.get(), nullptr);
            if (!drainPacketsToMuxer(
                    outFmt.get(), audioEnc->context.get(), outAudioStream, sharedPkt.get())) {
                return false;
            }
        }
        return true;
    };

    // Main export encoding loop
    if (doVideo) {
        auto lookupFullResVideoFrame =
            [&](const core::MediaAsset& asset,
                const core::RationalTime& sourcePts,
                bool reversePlaybackHint) -> std::shared_ptr<const media::VideoFrame> {
            const std::filesystem::path fullResPath = resolveOriginalMediaPath(asset);
            media::VideoDecoderOptions decOpts;
            decOpts.hwMode = media::HwAccelMode::Auto;
            decOpts.allowSoftwareFallback = true;

            auto decoded = decoderPool->decodeCachedFrame(*exportFrameCache,
                                                          asset.id,
                                                          fullResPath,
                                                          "original",
                                                          sourcePts,
                                                          reversePlaybackHint,
                                                          decOpts,
                                                          stopToken);
            if (!decoded) {
                return nullptr;
            }
            return decoded.value();
        };

        auto lookupAlphaMatte =
            [&](const core::Clip& clip,
                const core::MediaAsset& asset,
                const core::RationalTime& sourcePts) -> std::shared_ptr<const render::R8MattePlane> {
            if (!core::isMatteCacheValidForClip(clip, asset)) {
                return nullptr;
            }
            const auto mf = exportMatteCache->lookupFrame(
                clip.backgroundRemoval.matteCacheKey,
                clip.backgroundRemoval.matteCachePath,
                sourcePts);
            if (!mf || mf->byteSize() == 0) {
                return nullptr;
            }
            auto plane = std::make_shared<render::R8MattePlane>();
            plane->width = mf->width;
            plane->height = mf->height;
            plane->strideBytes = mf->strideBytes;
            plane->externalData = mf->r8Pixels.data();
            plane->externalByteSize = mf->byteSize();
            plane->ownerKeepAlive = mf;
            return plane;
        };

        for (std::int64_t frameIdx = 0; frameIdx < totalVideoFrames; ++frameIdx) {
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::InvalidState, "Export cancelled");
            }

            const core::RationalTime timelineTime =
                exportStart + core::RationalTime{frameIdx, fps};

            render::RenderFrameDescriptor renderDesc =
                render::RenderGraphCompiler::compileForTargetSizeWithHints(
                    snapshot,
                    timelineTime,
                    outW,
                    outH,
                    lookupFullResVideoFrame,
                    core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f},
                    lookupAlphaMatte);
            renderDesc.outputColorSpace = settings.colorSpace;

            auto rgbaRes = compositor->renderToRgba8(renderDesc);
            if (!rgbaRes) {
                return core::Err(rgbaRes.error().code, rgbaRes.error().message);
            }

            if (av_frame_make_writable(encVideoFrame.get()) < 0) {
                return core::Err(core::ErrorCode::InvalidState, "encVideoFrame not writable");
            }

            const std::uint8_t* srcSlice[4] = {rgbaRes->pixels.data(), nullptr, nullptr, nullptr};
            const int srcStride[4] = {static_cast<int>(rgbaRes->strideBytes), 0, 0, 0};
            if (sws_scale(rgbaToYuvSws.get(),
                          srcSlice,
                          srcStride,
                          0,
                          static_cast<int>(outH),
                          encVideoFrame->data,
                          encVideoFrame->linesize) <= 0) {
                return core::Err(core::ErrorCode::InvalidState, "RGBA->YUV sws_scale failed");
            }

            encVideoFrame->pts = frameIdx;
            encVideoFrame->duration = 1;

            if (avcodec_send_frame(videoEnc->context.get(), encVideoFrame.get()) < 0 ||
                !drainPacketsToMuxer(
                    outFmt.get(), videoEnc->context.get(), outVideoStream, sharedPkt.get(), 1)) {
                return core::Err(core::ErrorCode::InvalidState, "Video encode/mux failed");
            }

            // Interleave audio up to current video timestamp
            while (doAudio && mixedAudioFramesSoFar < totalAudioSamples &&
                   av_compare_ts(nextAudioEncoderPts,
                                 audioEnc->context->time_base,
                                 frameIdx + 1,
                                 videoEnc->context->time_base) <= 0) {
                if (stopToken.stop_requested()) {
                    return core::Err(core::ErrorCode::InvalidState, "Export cancelled");
                }
                if (!pumpNextAudioChunkAndEncode(false)) {
                    return core::Err(core::ErrorCode::InvalidState, "Audio encode/mux failed");
                }
            }

            if (onProgress) {
                const double p = static_cast<double>(frameIdx + 1) /
                                 static_cast<double>(totalVideoFrames) * 0.98;
                onProgress(ExportProgress{ExportPhase::Encoding,
                                          p,
                                          static_cast<std::uint64_t>(frameIdx + 1),
                                          static_cast<std::uint64_t>(totalVideoFrames),
                                          elapsedSecNow()});
            }
        }

        // Flush video encoder
        (void)avcodec_send_frame(videoEnc->context.get(), nullptr);
        if (!drainPacketsToMuxer(
                outFmt.get(), videoEnc->context.get(), outVideoStream, sharedPkt.get(), 1)) {
            return core::Err(core::ErrorCode::InvalidState, "Video encoder flush failed");
        }
    }

    // Drain any remaining audio chunks + flush audio encoder
    if (doAudio) {
        while (mixedAudioFramesSoFar < totalAudioSamples) {
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::InvalidState, "Export cancelled");
            }
            if (!pumpNextAudioChunkAndEncode(false)) {
                return core::Err(core::ErrorCode::InvalidState, "Audio encode/mux failed");
            }
            if (!doVideo && onProgress) {
                const double p = static_cast<double>(mixedAudioFramesSoFar) /
                                 static_cast<double>(totalAudioSamples) * 0.98;
                onProgress(
                    ExportProgress{ExportPhase::Encoding, p, 0, 0, elapsedSecNow()});
            }
        }
        if (!pumpNextAudioChunkAndEncode(true)) {
            return core::Err(core::ErrorCode::InvalidState, "Audio encoder flush failed");
        }
    }

    if (onProgress) {
        onProgress(ExportProgress{ExportPhase::Finalizing,
                                  0.99,
                                  static_cast<std::uint64_t>(totalVideoFrames),
                                  static_cast<std::uint64_t>(totalVideoFrames),
                                  elapsedSecNow()});
    }

    if (const int rc = av_write_trailer(outFmt.get()); rc < 0) {
        return core::Err(core::ErrorCode::IoError,
                         "Failed to write export container trailer: " + avErrorStr(rc));
    }

    // Close file handle BEFORE atomic replace or cancellation delete on Windows!
    outFmt.reset();

    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::InvalidState, "Export cancelled");
    }

    tempGuard.disarm();
    if (!atomicMoveReplace(tempPath, settings.outputPath)) {
        std::error_code rmEc;
        std::filesystem::remove(tempPath, rmEc);
        return core::Err(core::ErrorCode::IoError,
                         "Atomic rename of exported temp file to outputPath failed");
    }

    const double elapsedMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tStart)
            .count();

    if (onProgress) {
        onProgress(ExportProgress{ExportPhase::Completed,
                                  1.0,
                                  static_cast<std::uint64_t>(totalVideoFrames),
                                  static_cast<std::uint64_t>(totalVideoFrames),
                                  elapsedMs / 1000.0});
    }

    ExportResult finalRes;
    finalRes.outputPath = settings.outputPath;
    finalRes.videoEncoderName = videoEnc.has_value() ? videoEnc->encoderName : "none";
    finalRes.audioEncoderName = audioEnc.has_value() ? audioEnc->encoderName : "none";
    finalRes.encodedVideoFrames = static_cast<std::uint64_t>(totalVideoFrames);
    finalRes.encodedAudioSamples = static_cast<std::uint64_t>(mixedAudioFramesSoFar);
    finalRes.elapsedMs = elapsedMs;
    finalRes.bypassedProxies = allResolvedNonProxy;
    return finalRes;
}

} // namespace cutpro::export_engine
