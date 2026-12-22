#include <cutpro/audio/mixer/audio_clip_decoder.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libswresample/swresample.h>
}

namespace cutpro::audio {

namespace {

struct AvFormatInputDeleter {
    void operator()(AVFormatContext* ctx) const noexcept {
        if (ctx != nullptr) {
            avformat_close_input(&ctx);
        }
    }
};

struct AvCodecCtxDeleter {
    void operator()(AVCodecContext* ctx) const noexcept {
        if (ctx != nullptr) {
            avcodec_free_context(&ctx);
        }
    }
};

struct AvSwrDeleter {
    void operator()(SwrContext* ctx) const noexcept {
        if (ctx != nullptr) {
            swr_free(&ctx);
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

using FormatInputPtr = std::unique_ptr<AVFormatContext, AvFormatInputDeleter>;
using CodecCtxPtr = std::unique_ptr<AVCodecContext, AvCodecCtxDeleter>;
using SwrPtr = std::unique_ptr<SwrContext, AvSwrDeleter>;
using FramePtr = std::unique_ptr<AVFrame, AvFrameDeleter>;
using PacketPtr = std::unique_ptr<AVPacket, AvPacketDeleter>;

[[nodiscard]] std::string toUtf8Path(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    std::string out;
    out.reserve(u8.size());
    for (const char8_t c : u8) {
        out.push_back(static_cast<char>(c));
    }
    return out;
}

[[nodiscard]] std::string avErrStr(int rc) {
    std::array<char, AV_ERROR_MAX_STRING_SIZE> buf{};
    av_strerror(rc, buf.data(), buf.size());
    return std::string(buf.data());
}

} // namespace

struct AudioClipDecoder::Impl {
    std::uint32_t targetRate = 48000;
    FormatInputPtr fmtCtx;
    CodecCtxPtr decCtx;
    SwrPtr swrCtx;
    FramePtr frame;
    PacketPtr packet;
    int streamIndex = -1;
    AVStream* stream = nullptr;

    bool eofReached = false;
    bool cursorInitialized = false;
    std::int64_t windowStartSample = 0;
    std::deque<float> stereoSamples; // 2 floats per frame

    [[nodiscard]] std::int64_t windowFrameCount() const noexcept {
        return static_cast<std::int64_t>(stereoSamples.size() / 2U);
    }

    [[nodiscard]] std::int64_t windowEndSample() const noexcept {
        return windowStartSample + windowFrameCount();
    }

    void trimConsumedPrefix(std::int64_t keepFromSample) {
        if (keepFromSample <= windowStartSample) {
            return;
        }
        const std::int64_t dropFrames = std::min(keepFromSample - windowStartSample, windowFrameCount());
        if (dropFrames > 0) {
            stereoSamples.erase(
                stereoSamples.begin(),
                stereoSamples.begin() + static_cast<std::ptrdiff_t>(dropFrames * 2));
            windowStartSample += dropFrames;
        }
    }

    bool seekNear(std::int64_t targetSample) {
        const std::int64_t seekStreamTs = av_rescale_q(
            std::max<std::int64_t>(0, targetSample),
            AVRational{1, static_cast<int>(targetRate)},
            stream->time_base);

        if (av_seek_frame(fmtCtx.get(), streamIndex, seekStreamTs, AVSEEK_FLAG_BACKWARD) < 0) {
            (void)av_seek_frame(fmtCtx.get(), -1, 0, AVSEEK_FLAG_BACKWARD);
        }
        avcodec_flush_buffers(decCtx.get());
        (void)swr_init(swrCtx.get());
        stereoSamples.clear();
        eofReached = false;
        cursorInitialized = false;
        windowStartSample = std::max<std::int64_t>(0, targetSample);
        return true;
    }

    void appendConvertedFromFrame(const AVFrame* decoded, bool flushSwr) {
        if (decoded != nullptr && !cursorInitialized) {
            const std::int64_t rawPts = (decoded->best_effort_timestamp != AV_NOPTS_VALUE)
                                            ? decoded->best_effort_timestamp
                                            : decoded->pts;
            if (rawPts != AV_NOPTS_VALUE) {
                windowStartSample = std::max<std::int64_t>(
                    0,
                    av_rescale_q(
                        rawPts, stream->time_base, AVRational{1, static_cast<int>(targetRate)}));
            } else {
                windowStartSample = 0;
            }
            cursorInitialized = true;
        }

        const std::int64_t delay = swr_get_delay(swrCtx.get(), decCtx->sample_rate);
        const int inCount = (decoded != nullptr) ? decoded->nb_samples : 0;
        const int maxOut = static_cast<int>(av_rescale_rnd(
                               delay + inCount,
                               static_cast<int>(targetRate),
                               decCtx->sample_rate,
                               AV_ROUND_UP)) +
                           32;
        if (maxOut <= 0) {
            return;
        }

        std::vector<float> tmp(static_cast<std::size_t>(maxOut) * 2U);
        auto* dstPtr = reinterpret_cast<std::uint8_t*>(tmp.data());
        const std::uint8_t** srcPtrs =
            (decoded != nullptr) ? const_cast<const std::uint8_t**>(decoded->extended_data)
                                 : nullptr;

        const int produced = swr_convert(swrCtx.get(), &dstPtr, maxOut, srcPtrs, inCount);
        if (produced > 0) {
            if (!cursorInitialized) {
                windowStartSample = 0;
                cursorInitialized = true;
            }
            stereoSamples.insert(
                stereoSamples.end(), tmp.begin(), tmp.begin() + static_cast<std::ptrdiff_t>(produced * 2));
        }
        (void)flushSwr;
    }

    void decodeUntilSample(std::int64_t neededEndSample) {
        while (!eofReached && (!cursorInitialized || windowEndSample() < neededEndSample)) {
            const int readRc = av_read_frame(fmtCtx.get(), packet.get());
            if (readRc < 0) {
                // EOF: flush decoder and resampler
                (void)avcodec_send_packet(decCtx.get(), nullptr);
                while (avcodec_receive_frame(decCtx.get(), frame.get()) >= 0) {
                    appendConvertedFromFrame(frame.get(), false);
                    av_frame_unref(frame.get());
                }
                appendConvertedFromFrame(nullptr, true);
                eofReached = true;
                break;
            }

            if (packet->stream_index == streamIndex) {
                if (avcodec_send_packet(decCtx.get(), packet.get()) >= 0) {
                    for (;;) {
                        const int rc = avcodec_receive_frame(decCtx.get(), frame.get());
                        if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
                            break;
                        }
                        if (rc < 0) {
                            eofReached = true;
                            break;
                        }
                        appendConvertedFromFrame(frame.get(), false);
                        av_frame_unref(frame.get());
                    }
                }
            }
            av_packet_unref(packet.get());
        }
    }
};

AudioClipDecoder::AudioClipDecoder(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
AudioClipDecoder::~AudioClipDecoder() = default;

std::uint32_t AudioClipDecoder::targetSampleRate() const noexcept {
    return impl_->targetRate;
}

core::Result<std::unique_ptr<AudioClipDecoder>> AudioClipDecoder::open(
    const std::filesystem::path& filePath,
    std::uint32_t targetSampleRate) {
    if (filePath.empty() || targetSampleRate == 0) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Invalid filePath or targetSampleRate for AudioClipDecoder");
    }

    const std::string url = toUtf8Path(filePath);
    AVFormatContext* rawFmt = nullptr;
    if (const int rc = avformat_open_input(&rawFmt, url.c_str(), nullptr, nullptr); rc < 0) {
        return core::Err(core::ErrorCode::IoError,
                         "Failed to open audio file: " + avErrStr(rc));
    }
    FormatInputPtr fmtCtx(rawFmt);

    if (const int rc = avformat_find_stream_info(fmtCtx.get(), nullptr); rc < 0) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Failed to read stream info: " + avErrStr(rc));
    }

    const AVCodec* codec = nullptr;
    const int stIdx = av_find_best_stream(fmtCtx.get(), AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    if (stIdx < 0 || codec == nullptr) {
        return core::Err(core::ErrorCode::NotFound, "Media file has no decodable audio stream");
    }

    AVStream* st = fmtCtx->streams[stIdx];
    CodecCtxPtr decCtx(avcodec_alloc_context3(codec));
    if (!decCtx || avcodec_parameters_to_context(decCtx.get(), st->codecpar) < 0 ||
        avcodec_open2(decCtx.get(), codec, nullptr) < 0) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to open FFmpeg audio decoder");
    }
    if (decCtx->ch_layout.nb_channels <= 0) {
        av_channel_layout_default(&decCtx->ch_layout, 2);
    }

    AVChannelLayout stereoLayout{};
    av_channel_layout_default(&stereoLayout, 2);

    SwrContext* rawSwr = nullptr;
    const int swrRc = swr_alloc_set_opts2(&rawSwr,
                                          &stereoLayout,
                                          AV_SAMPLE_FMT_FLT,
                                          static_cast<int>(targetSampleRate),
                                          &decCtx->ch_layout,
                                          decCtx->sample_fmt,
                                          decCtx->sample_rate,
                                          0,
                                          nullptr);
    av_channel_layout_uninit(&stereoLayout);
    if (swrRc < 0 || rawSwr == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to allocate SwrContext");
    }
    SwrPtr swr(rawSwr);
    if (swr_init(swr.get()) < 0) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to initialize SwrContext");
    }

    auto impl = std::make_unique<Impl>();
    impl->targetRate = targetSampleRate;
    impl->fmtCtx = std::move(fmtCtx);
    impl->decCtx = std::move(decCtx);
    impl->swrCtx = std::move(swr);
    impl->frame = FramePtr(av_frame_alloc());
    impl->packet = PacketPtr(av_packet_alloc());
    impl->streamIndex = stIdx;
    impl->stream = st;

    if (!impl->frame || !impl->packet) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to allocate FFmpeg packet/frame");
    }

    return std::unique_ptr<AudioClipDecoder>(new AudioClipDecoder(std::move(impl)));
}

bool AudioClipDecoder::readStereoFrames(std::int64_t startSampleAtTargetRate,
                                        std::size_t frameCount,
                                        float* outInterleavedStereo) {
    if (outInterleavedStereo == nullptr || frameCount == 0) {
        return false;
    }

    std::memset(outInterleavedStereo, 0, frameCount * 2U * sizeof(float));

    std::size_t dstOffsetFrames = 0;
    std::int64_t readStart = startSampleAtTargetRate;
    if (readStart < 0) {
        const auto negFrames = static_cast<std::size_t>(
            std::min<std::int64_t>(-readStart, static_cast<std::int64_t>(frameCount)));
        dstOffsetFrames = negFrames;
        readStart = 0;
        if (dstOffsetFrames >= frameCount) {
            return true;
        }
    }

    const std::size_t neededFrames = frameCount - dstOffsetFrames;
    const std::int64_t neededEnd = readStart + static_cast<std::int64_t>(neededFrames);

    // Re-seek only if `readStart` is behind our window or > 2 seconds ahead of our sequential cursor
    const std::int64_t maxForwardDecodeJump = static_cast<std::int64_t>(impl_->targetRate) * 2;
    if (impl_->cursorInitialized &&
        (readStart < impl_->windowStartSample ||
         (readStart > impl_->windowEndSample() + maxForwardDecodeJump))) {
        (void)impl_->seekNear(readStart);
    } else if (!impl_->cursorInitialized && readStart > maxForwardDecodeJump) {
        (void)impl_->seekNear(readStart);
    }

    impl_->decodeUntilSample(neededEnd);

    if (!impl_->cursorInitialized || impl_->stereoSamples.empty()) {
        return true;
    }

    // Copy overlapping region [readStart, neededEnd) intersect [windowStartSample, windowEndSample)
    const std::int64_t winStart = impl_->windowStartSample;
    const std::int64_t winEnd = impl_->windowEndSample();
    const std::int64_t copyStart = std::max(readStart, winStart);
    const std::int64_t copyEnd = std::min(neededEnd, winEnd);

    if (copyEnd > copyStart) {
        const auto dstFrameIdx =
            dstOffsetFrames + static_cast<std::size_t>(copyStart - readStart);
        const auto srcFrameIdx = static_cast<std::size_t>(copyStart - winStart);
        const auto copyFrames = static_cast<std::size_t>(copyEnd - copyStart);

        for (std::size_t i = 0; i < copyFrames * 2U; ++i) {
            outInterleavedStereo[dstFrameIdx * 2U + i] = impl_->stereoSamples[srcFrameIdx * 2U + i];
        }
    }

    // Keep at most ~0.25s history behind `neededEnd` so sequential reads stay bounded in RAM
    const std::int64_t historySlack = static_cast<std::int64_t>(impl_->targetRate / 4U);
    impl_->trimConsumedPrefix(neededEnd - historySlack);
    return true;
}

} // namespace cutpro::audio
