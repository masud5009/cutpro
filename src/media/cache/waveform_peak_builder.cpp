#include <cutpro/media/cache/waveform_peak_builder.h>

#include "ffmpeg_raii.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>

namespace cutpro::media {

namespace {

struct PkfHeader {
    char magic[4] = {'C', 'P', 'P', 'K'};
    std::uint32_t version = WaveformPeakBuilder::kFormatVersion;
    std::uint32_t sampleRate = 0;
    std::uint32_t channels = 0;
    std::uint32_t samplesPerBucket = 0;
    std::uint32_t reserved = 0;
    std::uint64_t bucketCount = 0;
};
static_assert(sizeof(PkfHeader) == 32, "PkfHeader binary layout must be exactly 32 bytes");

} // namespace

core::Result<WaveformPeaks> WaveformPeakBuilder::buildFromMediaFile(
    const std::filesystem::path& mediaFilePath,
    std::uint32_t samplesPerBucket,
    std::stop_token stopToken) {
    if (mediaFilePath.empty() || samplesPerBucket == 0) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Invalid arguments passed to WaveformPeakBuilder::buildFromMediaFile");
    }

    const std::string utf8Url = ffmpeg::pathToUtf8Url(mediaFilePath);
    AVFormatContext* rawFmt = nullptr;
    const int openRc = avformat_open_input(&rawFmt, utf8Url.c_str(), nullptr, nullptr);
    if (openRc < 0 || rawFmt == nullptr) {
        return core::Err(core::ErrorCode::IoError,
                         "WaveformPeakBuilder failed to open file: " +
                             ffmpeg::errorToString(openRc));
    }
    ffmpeg::FormatInputPtr fmtCtx(rawFmt);

    if (avformat_find_stream_info(fmtCtx.get(), nullptr) < 0) {
        return core::Err(core::ErrorCode::ParseError, "avformat_find_stream_info failed");
    }

    const AVCodec* decoder = nullptr;
    const int audioStreamIdx =
        av_find_best_stream(fmtCtx.get(), AVMEDIA_TYPE_AUDIO, -1, -1, &decoder, 0);
    if (audioStreamIdx < 0 || decoder == nullptr) {
        return core::Err(core::ErrorCode::NotFound, "No decodable audio stream in media file");
    }

    const AVStream* aStream = fmtCtx->streams[audioStreamIdx];
    ffmpeg::CodecContextPtr codecCtx(avcodec_alloc_context3(decoder));
    if (!codecCtx) {
        return core::Err(core::ErrorCode::InvalidState, "avcodec_alloc_context3 failed");
    }
    if (avcodec_parameters_to_context(codecCtx.get(), aStream->codecpar) < 0) {
        return core::Err(core::ErrorCode::ParseError, "avcodec_parameters_to_context failed");
    }
    codecCtx->pkt_timebase = aStream->time_base;
    if (avcodec_open2(codecCtx.get(), decoder, nullptr) < 0) {
        return core::Err(core::ErrorCode::InvalidState, "avcodec_open2 failed for audio decoder");
    }

    if (codecCtx->ch_layout.nb_channels <= 0) {
        av_channel_layout_default(&codecCtx->ch_layout, 2);
    }
    const int numChannels = codecCtx->ch_layout.nb_channels;
    const int sampleRate = std::max(1, codecCtx->sample_rate);

    SwrContext* rawSwr = nullptr;
    const int swrRc = swr_alloc_set_opts2(
        &rawSwr,
        &codecCtx->ch_layout,
        AV_SAMPLE_FMT_FLTP,
        sampleRate,
        &codecCtx->ch_layout,
        codecCtx->sample_fmt,
        sampleRate,
        0,
        nullptr);
    if (swrRc < 0 || rawSwr == nullptr) {
        return core::Err(core::ErrorCode::InvalidState,
                         "swr_alloc_set_opts2 failed: " + ffmpeg::errorToString(swrRc));
    }
    ffmpeg::SwrContextPtr swrCtx(rawSwr);
    if (swr_init(swrCtx.get()) < 0) {
        return core::Err(core::ErrorCode::InvalidState, "swr_init failed");
    }

    WaveformPeaks result;
    result.sampleRate = static_cast<std::uint32_t>(sampleRate);
    result.channels = static_cast<std::uint32_t>(numChannels);
    result.samplesPerBucket = samplesPerBucket;
    result.channelPeaks.resize(static_cast<std::size_t>(numChannels));

    std::vector<float> curMin(static_cast<std::size_t>(numChannels),
                              std::numeric_limits<float>::max());
    std::vector<float> curMax(static_cast<std::size_t>(numChannels),
                              std::numeric_limits<float>::lowest());
    std::uint32_t inBucketCount = 0;

    auto resetRunningExtrema = [&]() {
        std::fill(curMin.begin(), curMin.end(), std::numeric_limits<float>::max());
        std::fill(curMax.begin(), curMax.end(), std::numeric_limits<float>::lowest());
        inBucketCount = 0;
    };

    auto flushRunningBucket = [&]() {
        if (inBucketCount == 0) {
            return;
        }
        for (std::size_t ch = 0; ch < static_cast<std::size_t>(numChannels); ++ch) {
            result.channelPeaks[ch].push_back(WaveformPeakBucket{curMin[ch], curMax[ch]});
        }
        resetRunningExtrema();
    };

    std::vector<std::vector<float>> planarScratch(static_cast<std::size_t>(numChannels));
    std::vector<std::uint8_t*> outPlanes(static_cast<std::size_t>(numChannels), nullptr);

    auto processConvertedSamples = [&](const AVFrame* inFrame) -> core::Result<void> {
        const std::int64_t delay = swr_get_delay(swrCtx.get(), sampleRate);
        const int inSamples = (inFrame != nullptr) ? inFrame->nb_samples : 0;
        const int maxOut = static_cast<int>(
            av_rescale_rnd(delay + inSamples, sampleRate, sampleRate, AV_ROUND_UP) + 32);
        if (maxOut <= 0) {
            return core::Result<void>::ok();
        }

        for (std::size_t ch = 0; ch < static_cast<std::size_t>(numChannels); ++ch) {
            if (planarScratch[ch].size() < static_cast<std::size_t>(maxOut)) {
                planarScratch[ch].resize(static_cast<std::size_t>(maxOut));
            }
            outPlanes[ch] = reinterpret_cast<std::uint8_t*>(planarScratch[ch].data());
        }

        const int converted = swr_convert(
            swrCtx.get(),
            outPlanes.data(),
            maxOut,
            inFrame != nullptr ? const_cast<const std::uint8_t**>(inFrame->extended_data)
                               : nullptr,
            inSamples);
        if (converted < 0) {
            return core::Err(core::ErrorCode::ParseError, "swr_convert failed");
        }

        for (int s = 0; s < converted; ++s) {
            for (std::size_t ch = 0; ch < static_cast<std::size_t>(numChannels); ++ch) {
                const float v = std::clamp(planarScratch[ch][static_cast<std::size_t>(s)], -1.0f, 1.0f);
                curMin[ch] = std::min(curMin[ch], v);
                curMax[ch] = std::max(curMax[ch], v);
            }
            ++inBucketCount;
            if (inBucketCount >= samplesPerBucket) {
                flushRunningBucket();
            }
        }
        return core::Result<void>::ok();
    };

    ffmpeg::PacketPtr pkt = ffmpeg::makePacket();
    ffmpeg::FramePtr frame = ffmpeg::makeFrame();
    if (!pkt || !frame) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to allocate audio packet/frame");
    }

    auto drainDecoder = [&]() -> core::Result<void> {
        for (;;) {
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Waveform generation cancelled via stop_token");
            }
            av_frame_unref(frame.get());
            const int recvRc = avcodec_receive_frame(codecCtx.get(), frame.get());
            if (recvRc == AVERROR(EAGAIN) || recvRc == AVERROR_EOF) {
                break;
            }
            if (recvRc < 0) {
                return core::Err(core::ErrorCode::ParseError,
                                 "Audio avcodec_receive_frame failed: " +
                                     ffmpeg::errorToString(recvRc));
            }
            if (const auto r = processConvertedSamples(frame.get()); !r) {
                return r;
            }
        }
        return core::Result<void>::ok();
    };

    while (av_read_frame(fmtCtx.get(), pkt.get()) >= 0) {
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::InvalidState,
                             "Waveform generation cancelled via stop_token");
        }
        if (pkt->stream_index == audioStreamIdx) {
            const int sendRc = avcodec_send_packet(codecCtx.get(), pkt.get());
            av_packet_unref(pkt.get());
            if (sendRc >= 0) {
                if (const auto r = drainDecoder(); !r) {
                    return core::Err(r.error().code, r.error().message);
                }
            }
        } else {
            av_packet_unref(pkt.get());
        }
    }

    (void)avcodec_send_packet(codecCtx.get(), nullptr);
    if (const auto r = drainDecoder(); !r) {
        return core::Err(r.error().code, r.error().message);
    }
    if (const auto r = processConvertedSamples(nullptr); !r) {
        return core::Err(r.error().code, r.error().message);
    }

    flushRunningBucket();
    return result;
}

core::Result<void> WaveformPeakBuilder::savePeakFile(const WaveformPeaks& peaks,
                                                     const std::filesystem::path& pkfFilePath) {
    if (pkfFilePath.empty() || peaks.sampleRate == 0 || peaks.channels == 0 ||
        peaks.samplesPerBucket == 0 ||
        peaks.channelPeaks.size() != static_cast<std::size_t>(peaks.channels)) {
        return core::Err(core::ErrorCode::InvalidArgument, "Invalid WaveformPeaks for savePeakFile");
    }

    const std::size_t buckets = peaks.bucketCount();
    for (const auto& chVec : peaks.channelPeaks) {
        if (chVec.size() != buckets) {
            return core::Err(core::ErrorCode::InvalidArgument,
                             "Mismatched channel bucket lengths in WaveformPeaks");
        }
    }

    std::error_code ec;
    if (const auto parent = pkfFilePath.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return core::Err(core::ErrorCode::IoError,
                             "Failed to create .pkf directory: " + ec.message());
        }
    }

    static std::atomic<std::uint64_t> sCounter{0};
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::path tempPath = pkfFilePath;
    tempPath += ".tmp." + std::to_string(stamp) + "_" +
                std::to_string(sCounter.fetch_add(1, std::memory_order_relaxed));

    PkfHeader header{};
    header.sampleRate = peaks.sampleRate;
    header.channels = peaks.channels;
    header.samplesPerBucket = peaks.samplesPerBucket;
    header.bucketCount = static_cast<std::uint64_t>(buckets);

    {
        std::ofstream ofs(tempPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return core::Err(core::ErrorCode::IoError, "Failed to open temporary .pkf file");
        }
        ofs.write(reinterpret_cast<const char*>(&header), sizeof(header));
        for (const auto& chVec : peaks.channelPeaks) {
            if (!chVec.empty()) {
                ofs.write(reinterpret_cast<const char*>(chVec.data()),
                          static_cast<std::streamsize>(chVec.size() * sizeof(WaveformPeakBucket)));
            }
        }
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tempPath, ec);
            return core::Err(core::ErrorCode::IoError, "Failed writing .pkf binary data");
        }
    }

    std::filesystem::rename(tempPath, pkfFilePath, ec);
    if (ec) {
        std::error_code remEc;
        std::filesystem::remove(tempPath, remEc);
        return core::Err(core::ErrorCode::IoError,
                         "Atomic rename failed for .pkf file: " + ec.message());
    }
    return core::Result<void>::ok();
}

core::Result<WaveformPeaks> WaveformPeakBuilder::loadPeakFile(
    const std::filesystem::path& pkfFilePath) {
    if (pkfFilePath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Empty .pkf path");
    }

    std::error_code ec;
    const auto totalSize = std::filesystem::file_size(pkfFilePath, ec);
    if (ec || totalSize < sizeof(PkfHeader)) {
        return core::Err(core::ErrorCode::ParseError,
                         "Peak cache file does not exist or is smaller than PkfHeader");
    }

    std::ifstream ifs(pkfFilePath, std::ios::binary);
    if (!ifs.is_open()) {
        return core::Err(core::ErrorCode::IoError, "Failed to open .pkf file for reading");
    }

    PkfHeader header{};
    ifs.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!ifs.good()) {
        return core::Err(core::ErrorCode::ParseError, "Failed reading .pkf header");
    }

    if (std::memcmp(header.magic, "CPPK", 4) != 0) {
        return core::Err(core::ErrorCode::ParseError, "Invalid .pkf magic signature");
    }
    if (header.version != kFormatVersion) {
        return core::Err(core::ErrorCode::UnsupportedSchemaVersion,
                         "Unsupported .pkf version: " + std::to_string(header.version));
    }
    if (header.sampleRate == 0 || header.channels == 0 || header.channels > 32 ||
        header.samplesPerBucket == 0) {
        return core::Err(core::ErrorCode::ParseError, "Invalid audio metadata in .pkf header");
    }

    const std::uint64_t expectedDataBytes =
        static_cast<std::uint64_t>(header.channels) * header.bucketCount *
        sizeof(WaveformPeakBucket);
    if (totalSize != (sizeof(PkfHeader) + expectedDataBytes)) {
        return core::Err(core::ErrorCode::ParseError, "Truncated or corrupt .pkf payload size");
    }

    WaveformPeaks out;
    out.sampleRate = header.sampleRate;
    out.channels = header.channels;
    out.samplesPerBucket = header.samplesPerBucket;
    out.channelPeaks.resize(static_cast<std::size_t>(header.channels));

    for (std::uint32_t ch = 0; ch < header.channels; ++ch) {
        auto& vec = out.channelPeaks[ch];
        vec.resize(static_cast<std::size_t>(header.bucketCount));
        if (header.bucketCount > 0) {
            ifs.read(reinterpret_cast<char*>(vec.data()),
                     static_cast<std::streamsize>(vec.size() * sizeof(WaveformPeakBucket)));
            if (!ifs.good()) {
                return core::Err(core::ErrorCode::IoError, "I/O error reading .pkf channel data");
            }
        }
    }

    return out;
}

} // namespace cutpro::media
