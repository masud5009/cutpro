#pragma once

#include "ffmpeg_raii.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <numbers>
#include <string>
#include <vector>

namespace cutpro::media::test {

struct SyntheticFrameSpec {
    std::int64_t ptsTicks = 0;
    std::int64_t durationTicks = 1;
    std::uint8_t y = 128;
    std::uint8_t u = 128;
    std::uint8_t v = 128;
    bool quadrantPattern = false; // If true, renders 4 distinct Y/U/V quadrants derived from (y,u,v)
};

struct SyntheticVideoConfig {
    int width = 160;
    int height = 120;
    AVRational timeBase{1, 1000};
    AVRational nominalFps{30, 1};
    AVColorPrimaries primaries = AVCOL_PRI_BT709;
    AVColorTransferCharacteristic transfer = AVCOL_TRC_BT709;
    AVColorSpace matrix = AVCOL_SPC_BT709;
    AVColorRange range = AVCOL_RANGE_MPEG;
    int rotationDegrees = 0;
    bool includeStereoAudio = false;
    int audioSampleRate = 48000;
    int totalAudioSamples = 24000;
    // Optional impulse marker timestamps (in seconds). When non-empty, writes a silent floor
    // with sharp Hann-windowed 1000 Hz tone bursts centered at each timestamp for A/V sync tests.
    std::vector<double> audioImpulseTimesSec;
    // Optional custom per-frame Y-luminance generator for motion-tracking tests.
    std::function<void(std::size_t frameIdx, int width, int height, std::uint8_t* planeY, int strideY)>
        customLumaGenerator;
};

// Generates a lossless YUV420P FFV1 video (plus optional stereo PCM audio) in Matroska (.mkv),
// supporting exact VFR timestamps, ColorSpace metadata, rotation matrices, and UTF-8 paths.
inline bool writeSyntheticFfv1Mkv(const std::filesystem::path& filePath,
                                  const SyntheticVideoConfig& cfg,
                                  const std::vector<SyntheticFrameSpec>& frames) {
    std::error_code ec;
    if (const auto parent = filePath.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }

    const std::string url = ffmpeg::pathToUtf8Url(filePath);
    AVFormatContext* rawOut = nullptr;
    if (avformat_alloc_output_context2(&rawOut, nullptr, "matroska", url.c_str()) < 0 ||
        rawOut == nullptr) {
        return false;
    }
    ffmpeg::FormatOutputPtr outCtx(rawOut);

    const AVCodec* vCodec = avcodec_find_encoder_by_name("ffv1");
    if (vCodec == nullptr) {
        vCodec = avcodec_find_encoder(AV_CODEC_ID_FFV1);
    }
    if (vCodec == nullptr) {
        return false;
    }

    AVStream* vStream = avformat_new_stream(outCtx.get(), nullptr);
    if (vStream == nullptr) {
        return false;
    }

    ffmpeg::CodecContextPtr vEnc(avcodec_alloc_context3(vCodec));
    if (!vEnc) {
        return false;
    }
    vEnc->width = cfg.width;
    vEnc->height = cfg.height;
    vEnc->time_base = cfg.timeBase;
    vEnc->framerate = cfg.nominalFps;
    vEnc->pix_fmt = AV_PIX_FMT_YUV420P;
    vEnc->color_primaries = cfg.primaries;
    vEnc->color_trc = cfg.transfer;
    vEnc->colorspace = cfg.matrix;
    vEnc->color_range = cfg.range;
    if ((outCtx->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
        vEnc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    if (avcodec_open2(vEnc.get(), vCodec, nullptr) < 0) {
        return false;
    }
    if (avcodec_parameters_from_context(vStream->codecpar, vEnc.get()) < 0) {
        return false;
    }
    vStream->time_base = cfg.timeBase;
    vStream->avg_frame_rate = cfg.nominalFps;
    vStream->r_frame_rate = cfg.nominalFps;

    if (cfg.rotationDegrees != 0) {
        AVPacketSideData* sd = av_packet_side_data_new(
            &vStream->codecpar->coded_side_data,
            &vStream->codecpar->nb_coded_side_data,
            AV_PKT_DATA_DISPLAYMATRIX,
            9 * sizeof(std::int32_t),
            0);
        if (sd != nullptr) {
            av_display_rotation_set(
                reinterpret_cast<std::int32_t*>(sd->data),
                static_cast<double>(cfg.rotationDegrees));
        }
    }

    AVStream* aStream = nullptr;
    ffmpeg::CodecContextPtr aEnc;
    if (cfg.includeStereoAudio) {
        const AVCodec* aCodec = avcodec_find_encoder(AV_CODEC_ID_PCM_S16LE);
        if (aCodec == nullptr) {
            return false;
        }
        aStream = avformat_new_stream(outCtx.get(), nullptr);
        aEnc.reset(avcodec_alloc_context3(aCodec));
        if (aStream == nullptr || !aEnc) {
            return false;
        }
        av_channel_layout_default(&aEnc->ch_layout, 2);
        aEnc->sample_rate = cfg.audioSampleRate;
        aEnc->sample_fmt = AV_SAMPLE_FMT_S16;
        aEnc->time_base = AVRational{1, cfg.audioSampleRate};
        if ((outCtx->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
            aEnc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        if (avcodec_open2(aEnc.get(), aCodec, nullptr) < 0) {
            return false;
        }
        if (avcodec_parameters_from_context(aStream->codecpar, aEnc.get()) < 0) {
            return false;
        }
        aStream->time_base = aEnc->time_base;
    }

    if ((outCtx->oformat->flags & AVFMT_NOFILE) == 0) {
        if (avio_open(&outCtx->pb, url.c_str(), AVIO_FLAG_WRITE) < 0) {
            return false;
        }
    }
    if (avformat_write_header(outCtx.get(), nullptr) < 0) {
        return false;
    }

    ffmpeg::PacketPtr pkt = ffmpeg::makePacket();
    auto drainStream = [&](AVCodecContext* enc, AVStream* st) -> bool {
        for (;;) {
            const int rc = avcodec_receive_packet(enc, pkt.get());
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
                return true;
            }
            if (rc < 0) {
                return false;
            }
            av_packet_rescale_ts(pkt.get(), enc->time_base, st->time_base);
            pkt->stream_index = st->index;
            if (av_interleaved_write_frame(outCtx.get(), pkt.get()) < 0) {
                return false;
            }
        }
    };

    ffmpeg::FramePtr vFrame = ffmpeg::makeFrame();
    vFrame->format = AV_PIX_FMT_YUV420P;
    vFrame->width = cfg.width;
    vFrame->height = cfg.height;
    if (av_frame_get_buffer(vFrame.get(), 32) < 0) {
        return false;
    }

    for (std::size_t frameIdx = 0; frameIdx < frames.size(); ++frameIdx) {
        const SyntheticFrameSpec& spec = frames[frameIdx];
        if (av_frame_make_writable(vFrame.get()) < 0) {
            return false;
        }
        if (cfg.customLumaGenerator) {
            cfg.customLumaGenerator(
                frameIdx, cfg.width, cfg.height, vFrame->data[0], vFrame->linesize[0]);
            for (int row = 0; row < cfg.height / 2; ++row) {
                std::memset(vFrame->data[1] + row * vFrame->linesize[1], spec.u, cfg.width / 2);
                std::memset(vFrame->data[2] + row * vFrame->linesize[2], spec.v, cfg.width / 2);
            }
        } else if (!spec.quadrantPattern) {
            for (int row = 0; row < cfg.height; ++row) {
                std::memset(vFrame->data[0] + row * vFrame->linesize[0], spec.y, cfg.width);
            }
            for (int row = 0; row < cfg.height / 2; ++row) {
                std::memset(vFrame->data[1] + row * vFrame->linesize[1], spec.u, cfg.width / 2);
                std::memset(vFrame->data[2] + row * vFrame->linesize[2], spec.v, cfg.width / 2);
            }
        } else {
            const int halfW = cfg.width / 2;
            const int halfH = cfg.height / 2;
            auto clampTv = [](int v) -> std::uint8_t {
                return static_cast<std::uint8_t>(std::clamp(v, 24, 220));
            };
            const std::uint8_t qY[4] = {
                clampTv(spec.y),
                clampTv(spec.y + 40),
                clampTv(spec.y + 80),
                clampTv(spec.y + 20),
            };
            const std::uint8_t qU[4] = {
                clampTv(spec.u),
                clampTv(spec.u + 30),
                clampTv(spec.u - 25),
                clampTv(spec.u + 15),
            };
            const std::uint8_t qV[4] = {
                clampTv(spec.v),
                clampTv(spec.v - 30),
                clampTv(spec.v + 25),
                clampTv(spec.v - 15),
            };
            for (int row = 0; row < cfg.height; ++row) {
                const int tb = (row < halfH) ? 0 : 2;
                std::memset(vFrame->data[0] + row * vFrame->linesize[0], qY[tb + 0], halfW);
                std::memset(
                    vFrame->data[0] + row * vFrame->linesize[0] + halfW, qY[tb + 1], cfg.width - halfW);
            }
            const int uvW = cfg.width / 2;
            const int uvHalfW = uvW / 2;
            const int uvH = cfg.height / 2;
            const int uvHalfH = uvH / 2;
            for (int row = 0; row < uvH; ++row) {
                const int tb = (row < uvHalfH) ? 0 : 2;
                std::memset(vFrame->data[1] + row * vFrame->linesize[1], qU[tb + 0], uvHalfW);
                std::memset(vFrame->data[1] + row * vFrame->linesize[1] + uvHalfW,
                            qU[tb + 1],
                            uvW - uvHalfW);
                std::memset(vFrame->data[2] + row * vFrame->linesize[2], qV[tb + 0], uvHalfW);
                std::memset(vFrame->data[2] + row * vFrame->linesize[2] + uvHalfW,
                            qV[tb + 1],
                            uvW - uvHalfW);
            }
        }
        vFrame->pts = spec.ptsTicks;
        vFrame->duration = spec.durationTicks;

        if (avcodec_send_frame(vEnc.get(), vFrame.get()) < 0 ||
            !drainStream(vEnc.get(), vStream)) {
            return false;
        }
    }
    (void)avcodec_send_frame(vEnc.get(), nullptr);
    if (!drainStream(vEnc.get(), vStream)) {
        return false;
    }

    if (cfg.includeStereoAudio && aStream != nullptr && aEnc) {
        constexpr int kChunkSamples = 1024;
        ffmpeg::FramePtr aFrame = ffmpeg::makeFrame();
        aFrame->format = AV_SAMPLE_FMT_S16;
        av_channel_layout_default(&aFrame->ch_layout, 2);
        aFrame->sample_rate = cfg.audioSampleRate;
        aFrame->nb_samples = kChunkSamples;
        if (av_frame_get_buffer(aFrame.get(), 0) < 0) {
            return false;
        }

        int written = 0;
        while (written < cfg.totalAudioSamples) {
            const int count = std::min(kChunkSamples, cfg.totalAudioSamples - written);
            if (av_frame_make_writable(aFrame.get()) < 0) {
                return false;
            }
            aFrame->nb_samples = count;
            aFrame->pts = written;

            auto* interleaved = reinterpret_cast<std::int16_t*>(aFrame->data[0]);
            for (int i = 0; i < count; ++i) {
                const int globalIdx = written + i;
                const double t = static_cast<double>(globalIdx) / cfg.audioSampleRate;
                double ch0 = 0.0;
                double ch1 = 0.0;
                if (!cfg.audioImpulseTimesSec.empty()) {
                    constexpr double kBurstHalfSec = 0.004; // +/- 4 ms (8 ms Hann burst)
                    for (const double markSec : cfg.audioImpulseTimesSec) {
                        const double dt = t - markSec;
                        if (std::abs(dt) <= kBurstHalfSec) {
                            const double u = (dt + kBurstHalfSec) / (2.0 * kBurstHalfSec);
                            const double env =
                                0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * u));
                            const double burst =
                                0.90 * env * std::cos(2.0 * std::numbers::pi * 1000.0 * dt);
                            ch0 += burst;
                            ch1 += burst;
                        }
                    }
                    ch0 = std::clamp(ch0, -0.98, 0.98);
                    ch1 = std::clamp(ch1, -0.98, 0.98);
                } else {
                    // Ch 0: 0.5 amplitude 440 Hz sine, with a sharp +0.90 / -0.85 impulse around sample 1200
                    ch0 = 0.5 * std::sin(2.0 * std::numbers::pi * 440.0 * t);
                    if (globalIdx == 1200) ch0 = 0.90;
                    if (globalIdx == 1201) ch0 = -0.85;
                    // Ch 1: 0.25 amplitude 220 Hz sine
                    ch1 = 0.25 * std::sin(2.0 * std::numbers::pi * 220.0 * t);
                }

                interleaved[2 * i + 0] = static_cast<std::int16_t>(std::lround(ch0 * 32767.0));
                interleaved[2 * i + 1] = static_cast<std::int16_t>(std::lround(ch1 * 32767.0));
            }

            if (avcodec_send_frame(aEnc.get(), aFrame.get()) < 0 ||
                !drainStream(aEnc.get(), aStream)) {
                return false;
            }
            written += count;
        }
        (void)avcodec_send_frame(aEnc.get(), nullptr);
        if (!drainStream(aEnc.get(), aStream)) {
            return false;
        }
    }

    return av_write_trailer(outCtx.get()) >= 0;
}

// Encodes a small H.264 MP4 clip using available LGPL/OS encoders (`h264_mf` or `h264_amf`)
// so hardware `D3D11VA` / `QSV` / `AMF` decoding can be verified on real H.264 bitstreams.
inline bool writeSyntheticH264Mp4(const std::filesystem::path& filePath,
                                  int width = 320,
                                  int height = 240,
                                  int frameCount = 24) {
    std::error_code ec;
    if (const auto parent = filePath.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }

    const std::string url = ffmpeg::pathToUtf8Url(filePath);
    AVFormatContext* rawOut = nullptr;
    if (avformat_alloc_output_context2(&rawOut, nullptr, "mp4", url.c_str()) < 0 ||
        rawOut == nullptr) {
        return false;
    }
    ffmpeg::FormatOutputPtr outCtx(rawOut);

    const char* encoderCandidates[] = {"h264_amf", "h264_qsv", "h264_mf"};
    const AVCodec* chosenCodec = nullptr;
    ffmpeg::CodecContextPtr encCtx;
    AVPixelFormat chosenPixFmt = AV_PIX_FMT_NV12;

    for (const char* encName : encoderCandidates) {
        const AVCodec* cand = avcodec_find_encoder_by_name(encName);
        if (cand == nullptr) {
            continue;
        }
        ffmpeg::CodecContextPtr ctx(avcodec_alloc_context3(cand));
        if (!ctx) {
            continue;
        }
        ctx->width = width;
        ctx->height = height;
        ctx->time_base = AVRational{1, 30};
        ctx->framerate = AVRational{30, 1};
        ctx->bit_rate = 800000;
        ctx->gop_size = 12;
        ctx->max_b_frames = 0;
        ctx->pix_fmt = AV_PIX_FMT_NV12;
        if ((outCtx->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
            ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        if (avcodec_open2(ctx.get(), cand, nullptr) == 0) {
            chosenCodec = cand;
            chosenPixFmt = ctx->pix_fmt;
            encCtx = std::move(ctx);
            break;
        }
    }

    if (!encCtx || chosenCodec == nullptr) {
        return false;
    }

    AVStream* st = avformat_new_stream(outCtx.get(), nullptr);
    if (st == nullptr || avcodec_parameters_from_context(st->codecpar, encCtx.get()) < 0) {
        return false;
    }
    st->time_base = encCtx->time_base;

    if ((outCtx->oformat->flags & AVFMT_NOFILE) == 0) {
        if (avio_open(&outCtx->pb, url.c_str(), AVIO_FLAG_WRITE) < 0) {
            return false;
        }
    }
    if (avformat_write_header(outCtx.get(), nullptr) < 0) {
        return false;
    }

    ffmpeg::FramePtr frame = ffmpeg::makeFrame();
    frame->format = chosenPixFmt;
    frame->width = width;
    frame->height = height;
    if (av_frame_get_buffer(frame.get(), 32) < 0) {
        return false;
    }

    ffmpeg::PacketPtr pkt = ffmpeg::makePacket();
    auto drain = [&]() -> bool {
        for (;;) {
            const int rc = avcodec_receive_packet(encCtx.get(), pkt.get());
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
                return true;
            }
            if (rc < 0) {
                return false;
            }
            av_packet_rescale_ts(pkt.get(), encCtx->time_base, st->time_base);
            pkt->stream_index = st->index;
            if (av_interleaved_write_frame(outCtx.get(), pkt.get()) < 0) {
                return false;
            }
        }
    };

    for (int i = 0; i < frameCount; ++i) {
        if (av_frame_make_writable(frame.get()) < 0) {
            return false;
        }
        const auto luma = static_cast<std::uint8_t>(32 + (i * 7) % 180);
        for (int y = 0; y < height; ++y) {
            std::memset(frame->data[0] + y * frame->linesize[0], luma, width);
        }
        for (int y = 0; y < height / 2; ++y) {
            std::memset(frame->data[1] + y * frame->linesize[1], 128, width);
        }
        frame->pts = i;
        if (avcodec_send_frame(encCtx.get(), frame.get()) < 0 || !drain()) {
            return false;
        }
    }
    (void)avcodec_send_frame(encCtx.get(), nullptr);
    if (!drain()) {
        return false;
    }
    return av_write_trailer(outCtx.get()) >= 0;
}

} // namespace cutpro::media::test
