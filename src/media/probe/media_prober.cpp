#include <cutpro/media/probe/media_prober.h>

#include "ffmpeg_raii.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace cutpro::media {

namespace {

[[nodiscard]] int extractStreamRotationDegrees(const AVStream* stream) noexcept {
    if (stream == nullptr || stream->codecpar == nullptr) {
        return 0;
    }

    const AVPacketSideData* sd = av_packet_side_data_get(
        stream->codecpar->coded_side_data,
        stream->codecpar->nb_coded_side_data,
        AV_PKT_DATA_DISPLAYMATRIX);
    if (sd != nullptr && sd->size >= 9 * sizeof(std::int32_t)) {
        const double angle =
            av_display_rotation_get(reinterpret_cast<const std::int32_t*>(sd->data));
        if (std::isfinite(angle)) {
            int deg = static_cast<int>(std::lround(-angle)) % 360;
            if (deg < 0) {
                deg += 360;
            }
            return deg;
        }
    }

    if (stream->metadata != nullptr) {
        if (const AVDictionaryEntry* rotTag =
                av_dict_get(stream->metadata, "rotate", nullptr, 0);
            rotTag != nullptr && rotTag->value != nullptr) {
            int deg = std::atoi(rotTag->value) % 360;
            if (deg < 0) {
                deg += 360;
            }
            return deg;
        }
    }
    return 0;
}

[[nodiscard]] bool detectVfrViaPacketSampling(AVFormatContext* fmtCtx,
                                              int videoStreamIndex,
                                              const AVStream* videoStream,
                                              std::size_t maxSamplePackets) {
    // 1. Metadata heuristic: large divergence between avg_frame_rate and r_frame_rate
    if (videoStream->avg_frame_rate.num > 0 && videoStream->avg_frame_rate.den > 0 &&
        videoStream->r_frame_rate.num > 0 && videoStream->r_frame_rate.den > 0) {
        const double avgFps = av_q2d(videoStream->avg_frame_rate);
        const double realFps = av_q2d(videoStream->r_frame_rate);
        if (avgFps > 0.1 && realFps > 0.1) {
            const double relDiff = std::abs(avgFps - realFps) / realFps;
            if (relDiff > 0.015) {
                return true;
            }
        }
    }

    if (maxSamplePackets < 4) {
        return false;
    }

    // 2. Bounded packet-PTS delta sampling (sorted by PTS so B-frame decode order is handled properly)
    ffmpeg::PacketPtr pkt = ffmpeg::makePacket();
    if (!pkt) {
        return false;
    }

    std::vector<std::int64_t> ptsSamples;
    ptsSamples.reserve(maxSamplePackets);

    std::size_t totalReadGuard = 0;
    const std::size_t maxTotalPackets = maxSamplePackets * 4;
    while (ptsSamples.size() < maxSamplePackets && totalReadGuard < maxTotalPackets) {
        const int rc = av_read_frame(fmtCtx, pkt.get());
        if (rc < 0) {
            break;
        }
        ++totalReadGuard;
        if (pkt->stream_index == videoStreamIndex) {
            const std::int64_t ts = (pkt->pts != AV_NOPTS_VALUE) ? pkt->pts : pkt->dts;
            if (ts != AV_NOPTS_VALUE) {
                ptsSamples.push_back(ts);
            }
        }
        av_packet_unref(pkt.get());
    }

    if (ptsSamples.size() < 4) {
        return false;
    }

    std::sort(ptsSamples.begin(), ptsSamples.end());

    std::vector<std::int64_t> deltas;
    deltas.reserve(ptsSamples.size() - 1);
    for (std::size_t i = 1; i < ptsSamples.size(); ++i) {
        const std::int64_t d = ptsSamples[i] - ptsSamples[i - 1];
        if (d > 0) {
            deltas.push_back(d);
        }
    }

    if (deltas.size() < 3) {
        return false;
    }

    std::sort(deltas.begin(), deltas.end());
    const std::int64_t minDelta = deltas.front();
    const std::int64_t maxDelta = deltas.back();
    const std::int64_t medianDelta = deltas[deltas.size() / 2];

    // Allow +-1 tick container rounding jitter (e.g., 1000 Hz Matroska timestamps for 29.97 fps: 33ms/34ms)
    const std::int64_t jitterAllowance = std::max<std::int64_t>(1, medianDelta / 25);
    return (maxDelta - minDelta) > jitterAllowance;
}

[[nodiscard]] std::string filenameUtf8(const std::filesystem::path& filePath) {
    return ffmpeg::pathToUtf8Url(filePath.filename());
}

} // namespace

core::Result<ProbedMediaInfo> MediaProber::probeFile(const std::filesystem::path& filePath,
                                                     const core::AssetId& assignedId,
                                                     const ProbeOptions& options) {
    if (filePath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "MediaProber filePath cannot be empty");
    }

    std::error_code fsEc;
    if (!std::filesystem::exists(filePath, fsEc) || fsEc) {
        return core::Err(core::ErrorCode::NotFound, "Media file does not exist");
    }

    const std::string utf8Url = ffmpeg::pathToUtf8Url(filePath);
    AVFormatContext* rawFmt = nullptr;
    const int openRc = avformat_open_input(&rawFmt, utf8Url.c_str(), nullptr, nullptr);
    if (openRc < 0 || rawFmt == nullptr) {
        return core::Err(core::ErrorCode::IoError,
                         "avformat_open_input failed: " + ffmpeg::errorToString(openRc));
    }
    ffmpeg::FormatInputPtr fmtCtx(rawFmt);

    const int infoRc = avformat_find_stream_info(fmtCtx.get(), nullptr);
    if (infoRc < 0) {
        return core::Err(core::ErrorCode::ParseError,
                         "avformat_find_stream_info failed: " + ffmpeg::errorToString(infoRc));
    }

    ProbedMediaInfo result;
    result.containerFormat =
        (fmtCtx->iformat != nullptr && fmtCtx->iformat->name != nullptr)
            ? std::string(fmtCtx->iformat->name)
            : std::string{};

    result.primaryVideoStreamIndex =
        av_find_best_stream(fmtCtx.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (result.primaryVideoStreamIndex < 0) {
        result.primaryVideoStreamIndex = -1;
    }

    result.primaryAudioStreamIndex =
        av_find_best_stream(fmtCtx.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (result.primaryAudioStreamIndex < 0) {
        result.primaryAudioStreamIndex = -1;
    }

    if (result.primaryVideoStreamIndex < 0 && result.primaryAudioStreamIndex < 0) {
        return core::Err(core::ErrorCode::ParseError,
                         "Media container contains neither decodable video nor audio streams");
    }

    core::MediaAsset& asset = result.asset;
    asset.id = assignedId.empty() ? core::AssetId{filenameUtf8(filePath)} : assignedId;
    asset.name = filenameUtf8(filePath);
    asset.filePath = filePath;

    core::Rational preferredRate = core::kRate30;

    if (result.primaryVideoStreamIndex >= 0) {
        const AVStream* vStream = fmtCtx->streams[result.primaryVideoStreamIndex];
        const AVCodecParameters* vPar = vStream->codecpar;

        AVRational fpsGuess = av_guess_frame_rate(fmtCtx.get(), const_cast<AVStream*>(vStream), nullptr);
        if (fpsGuess.num <= 0 || fpsGuess.den <= 0) {
            fpsGuess = vStream->avg_frame_rate;
        }
        core::Rational nominalFps = ffmpeg::toCoreRational(fpsGuess, core::kRate30);
        preferredRate = nominalFps;

        const char* pixFmtName =
            av_get_pix_fmt_name(static_cast<AVPixelFormat>(vPar->format));
        const AVCodecDescriptor* codecDesc = avcodec_descriptor_get(vPar->codec_id);

        core::VideoStreamInfo vInfo;
        vInfo.width = static_cast<std::uint32_t>(std::max(0, vPar->width));
        vInfo.height = static_cast<std::uint32_t>(std::max(0, vPar->height));
        vInfo.nominalFps = nominalFps;
        vInfo.pixelFormat = pixFmtName != nullptr ? std::string(pixFmtName) : std::string{};
        vInfo.codecName =
            (codecDesc != nullptr && codecDesc->name != nullptr) ? std::string(codecDesc->name)
                                                                 : std::string{};
        vInfo.colorSpace = ffmpeg::mapColorSpace(
            vPar->color_primaries,
            vPar->color_trc,
            vPar->color_space,
            vPar->color_range,
            vPar->width,
            vPar->height);
        vInfo.rotationDegrees = extractStreamRotationDegrees(vStream);

        const bool isAttachedPic = (vStream->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
        const bool isSingleImageCodec =
            (vPar->codec_id == AV_CODEC_ID_PNG || vPar->codec_id == AV_CODEC_ID_WEBP ||
             vPar->codec_id == AV_CODEC_ID_BMP) &&
            (vStream->nb_frames == 1);

        if (!isAttachedPic && !isSingleImageCodec) {
            vInfo.isVfr = detectVfrViaPacketSampling(
                fmtCtx.get(), result.primaryVideoStreamIndex, vStream, options.maxVfrSamplePackets);
        }
        asset.video = std::move(vInfo);
    }

    if (result.primaryAudioStreamIndex >= 0) {
        const AVStream* aStream = fmtCtx->streams[result.primaryAudioStreamIndex];
        const AVCodecParameters* aPar = aStream->codecpar;
        const AVCodecDescriptor* codecDesc = avcodec_descriptor_get(aPar->codec_id);

        core::AudioStreamInfo aInfo;
        aInfo.sampleRate = static_cast<std::uint32_t>(std::max(1, aPar->sample_rate));
        aInfo.channels = static_cast<std::uint32_t>(std::max(1, aPar->ch_layout.nb_channels));
        aInfo.codecName =
            (codecDesc != nullptr && codecDesc->name != nullptr) ? std::string(codecDesc->name)
                                                                 : std::string{};
        asset.audio = std::move(aInfo);

        if (!asset.video.has_value()) {
            preferredRate = core::Rational{static_cast<std::int64_t>(aInfo.sampleRate), 1};
        }
    }

    // Determine MediaKind
    if (asset.video.has_value() && asset.audio.has_value()) {
        asset.kind = core::MediaKind::VideoAudio;
    } else if (asset.video.has_value()) {
        asset.kind = core::MediaKind::Video;
    } else {
        asset.kind = core::MediaKind::Audio;
    }

    // Compute canonical RationalTime duration from container or max stream duration
    core::RationalTime bestDuration{0, preferredRate};
    if (fmtCtx->duration != AV_NOPTS_VALUE && fmtCtx->duration > 0) {
        const core::RationalTime containerDur{
            fmtCtx->duration, core::Rational{AV_TIME_BASE, 1}};
        bestDuration = containerDur.rescaledTo(preferredRate, core::RoundingMode::Nearest);
    }

    for (unsigned int i = 0; i < fmtCtx->nb_streams; ++i) {
        const AVStream* st = fmtCtx->streams[i];
        if (st->duration != AV_NOPTS_VALUE && st->duration > 0 && st->time_base.num > 0 &&
            st->time_base.den > 0) {
            const core::Rational streamRate{st->time_base.den, st->time_base.num};
            const core::RationalTime stDur{st->duration, streamRate};
            if (stDur > bestDuration) {
                bestDuration = stDur.rescaledTo(preferredRate, core::RoundingMode::Nearest);
            }
        }
    }
    asset.duration = bestDuration;

    return result;
}

} // namespace cutpro::media
