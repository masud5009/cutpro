#pragma once

// Shared by the writers of this folder: RAII for FFmpeg's muxer types and safe publishing of files.

#include <cutpro/core/model/media_asset.h>
#include <cutpro/export/presets/export_settings.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/avutil.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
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

[[nodiscard]] inline std::string toUtf8Path(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    std::string out;
    out.reserve(u8.size());
    for (const char8_t c : u8) {
        out.push_back(static_cast<char>(c));
    }
    return out;
}

[[nodiscard]] inline std::string avErrorStr(int rc) {
    std::array<char, AV_ERROR_MAX_STRING_SIZE> buf{};
    av_strerror(rc, buf.data(), buf.size());
    return std::string(buf.data());
}

[[nodiscard]] inline const char* muxerFormatName(ExportContainer container) noexcept {
    switch (container) {
        case ExportContainer::Wav:
            return "wav";
        case ExportContainer::M4a:
            return "ipod";
        case ExportContainer::Mov:
            return "mov";
        case ExportContainer::Mp4:
        default:
            return "mp4";
    }
}

[[nodiscard]] inline std::filesystem::path makeTempSiblingPath(const std::filesystem::path& outputPath) {
    static std::atomic<std::uint64_t> sCounter{1};
    const auto id = sCounter.fetch_add(1, std::memory_order_relaxed);
    const std::string suffix = ".tmp." + std::to_string(id);
    std::u8string u8 = outputPath.u8string();
    u8.append(suffix.begin(), suffix.end());
    return std::filesystem::path(u8);
}

[[nodiscard]] inline bool atomicMoveReplace(const std::filesystem::path& tempPath,
                                     const std::filesystem::path& finalPath,
                                     bool allowReplace = true) noexcept {
#ifdef _WIN32
    const DWORD flags =
        MOVEFILE_WRITE_THROUGH | (allowReplace ? MOVEFILE_REPLACE_EXISTING : 0);
    return MoveFileExW(tempPath.c_str(), finalPath.c_str(), flags) != 0;
#else
    std::error_code ec;
    if (!allowReplace && std::filesystem::exists(finalPath, ec)) {
        return false;
    }
    std::filesystem::rename(tempPath, finalPath, ec);
    return !ec;
#endif
}

[[nodiscard]] inline int selectSwsMatrixTable(core::MatrixCoefficients m) noexcept {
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

[[nodiscard]] inline bool drainPacketsToMuxer(AVFormatContext* outFmt,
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

} // namespace cutpro::export_engine
