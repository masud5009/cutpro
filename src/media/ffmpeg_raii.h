#pragma once

#include <cutpro/core/math/color_space.h>
#include <cutpro/core/time/rational.h>

#include <array>
#include <filesystem>
#include <memory>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/buffer.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace cutpro::media::ffmpeg {

struct FormatInputDeleter {
    void operator()(AVFormatContext* ctx) const noexcept {
        if (ctx != nullptr) {
            avformat_close_input(&ctx);
        }
    }
};

struct FormatOutputDeleter {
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

struct CodecContextDeleter {
    void operator()(AVCodecContext* ctx) const noexcept {
        if (ctx != nullptr) {
            avcodec_free_context(&ctx);
        }
    }
};

struct FrameDeleter {
    void operator()(AVFrame* frame) const noexcept {
        if (frame != nullptr) {
            av_frame_free(&frame);
        }
    }
};

struct PacketDeleter {
    void operator()(AVPacket* pkt) const noexcept {
        if (pkt != nullptr) {
            av_packet_free(&pkt);
        }
    }
};

struct SwsContextDeleter {
    void operator()(SwsContext* ctx) const noexcept {
        if (ctx != nullptr) {
            sws_freeContext(ctx);
        }
    }
};

struct SwrContextDeleter {
    void operator()(SwrContext* ctx) const noexcept {
        if (ctx != nullptr) {
            swr_free(&ctx);
        }
    }
};

struct BufferRefDeleter {
    void operator()(AVBufferRef* ref) const noexcept {
        if (ref != nullptr) {
            av_buffer_unref(&ref);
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

using FormatInputPtr = std::unique_ptr<AVFormatContext, FormatInputDeleter>;
using FormatOutputPtr = std::unique_ptr<AVFormatContext, FormatOutputDeleter>;
using CodecContextPtr = std::unique_ptr<AVCodecContext, CodecContextDeleter>;
using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;
using PacketPtr = std::unique_ptr<AVPacket, PacketDeleter>;
using SwsContextPtr = std::unique_ptr<SwsContext, SwsContextDeleter>;
using SwrContextPtr = std::unique_ptr<SwrContext, SwrContextDeleter>;
using BufferRefPtr = std::unique_ptr<AVBufferRef, BufferRefDeleter>;
using AudioFifoPtr = std::unique_ptr<AVAudioFifo, AudioFifoDeleter>;

[[nodiscard]] inline FramePtr makeFrame() noexcept {
    return FramePtr(av_frame_alloc());
}

[[nodiscard]] inline PacketPtr makePacket() noexcept {
    return PacketPtr(av_packet_alloc());
}

[[nodiscard]] inline std::string errorToString(int averr) {
    std::array<char, AV_ERROR_MAX_STRING_SIZE> buf{};
    av_strerror(averr, buf.data(), buf.size());
    return std::string(buf.data());
}

// FFmpeg on Windows converts UTF-8 URLs to UTF-16 internally via MultiByteToWideChar(CP_UTF8).
[[nodiscard]] inline std::string pathToUtf8Url(const std::filesystem::path& filePath) {
    const std::u8string u8 = filePath.u8string();
    std::string out;
    out.reserve(u8.size());
    for (const char8_t c : u8) {
        out.push_back(static_cast<char>(c));
    }
    return out;
}

[[nodiscard]] inline core::Rational toCoreRational(AVRational r,
                                                   core::Rational fallback = core::Rational{1, 1}) noexcept {
    if (r.num > 0 && r.den > 0) {
        return core::Rational{r.num, r.den};
    }
    return fallback;
}

[[nodiscard]] inline core::ColorSpace mapColorSpace(AVColorPrimaries primaries,
                                                    AVColorTransferCharacteristic trc,
                                                    AVColorSpace matrix,
                                                    AVColorRange range,
                                                    int width,
                                                    int height) noexcept {
    const bool isHdOrLarger = (width >= 1280 || height >= 720);
    core::ColorSpace out;

    switch (primaries) {
        case AVCOL_PRI_BT470BG:
        case AVCOL_PRI_SMPTE170M:
        case AVCOL_PRI_SMPTE240M:
            out.primaries = core::ColorPrimaries::BT601;
            break;
        case AVCOL_PRI_BT2020:
            out.primaries = core::ColorPrimaries::BT2020;
            break;
        case AVCOL_PRI_BT709:
            out.primaries = core::ColorPrimaries::BT709;
            break;
        default:
            out.primaries =
                isHdOrLarger ? core::ColorPrimaries::BT709 : core::ColorPrimaries::BT601;
            break;
    }

    switch (trc) {
        case AVCOL_TRC_IEC61966_2_1:
            out.transfer = core::TransferCharacteristics::SRGB;
            break;
        case AVCOL_TRC_SMPTE2084:
            out.transfer = core::TransferCharacteristics::PQ;
            break;
        case AVCOL_TRC_ARIB_STD_B67:
            out.transfer = core::TransferCharacteristics::HLG;
            break;
        case AVCOL_TRC_LINEAR:
            out.transfer = core::TransferCharacteristics::Linear;
            break;
        case AVCOL_TRC_BT709:
        default:
            out.transfer = core::TransferCharacteristics::BT709;
            break;
    }

    switch (matrix) {
        case AVCOL_SPC_RGB:
            out.matrix = core::MatrixCoefficients::IdentityRGB;
            break;
        case AVCOL_SPC_BT470BG:
        case AVCOL_SPC_SMPTE170M:
        case AVCOL_SPC_SMPTE240M:
            out.matrix = core::MatrixCoefficients::BT601;
            break;
        case AVCOL_SPC_BT2020_NCL:
        case AVCOL_SPC_BT2020_CL:
            out.matrix = core::MatrixCoefficients::BT2020NCL;
            break;
        case AVCOL_SPC_BT709:
            out.matrix = core::MatrixCoefficients::BT709;
            break;
        default:
            out.matrix =
                isHdOrLarger ? core::MatrixCoefficients::BT709 : core::MatrixCoefficients::BT601;
            break;
    }

    out.range = (range == AVCOL_RANGE_JPEG) ? core::ColorRange::Full : core::ColorRange::Limited;
    return out;
}

} // namespace cutpro::media::ffmpeg
