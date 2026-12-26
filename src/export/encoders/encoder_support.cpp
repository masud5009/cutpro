#include <cutpro/export/encoders/encoder_support.h>

#include <cutpro/export/encoders/hw_sw_encoder_selector.h>

#include "../pipeline/mux_util.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <sstream>
#include <utility>
#include <vector>

namespace cutpro::export_engine {

namespace {

constexpr std::size_t kMaxAnswers = 256;

[[nodiscard]] const char* displayCodecName(VideoCodecPreference codec) noexcept {
    switch (codec) {
        case VideoCodecPreference::H264: return "H.264";
        case VideoCodecPreference::Hevc: return "H.265";
        case VideoCodecPreference::Av1: return "AV1";
        case VideoCodecPreference::ProRes: return "ProRes";
        case VideoCodecPreference::None: return "none";
    }
    return "video";
}

[[nodiscard]] std::string formatFpsShort(const core::Rational& fps) {
    if (fps.num <= 0 || fps.den <= 0) {
        return {};
    }
    const double v = std::round(fps.toDouble() * 100.0) / 100.0;
    std::ostringstream oss;
    oss << v;
    return oss.str();
}

[[nodiscard]] bool isPreferredCodec(VideoCodecPreference codec) noexcept {
    return codec == VideoCodecPreference::H264 ||
           codec == VideoCodecPreference::Hevc ||
           codec == VideoCodecPreference::Av1 ||
           codec == VideoCodecPreference::ProRes;
}

struct Answers {
    std::mutex mutex;
    std::vector<std::pair<EncoderQuestion, std::string>> list; // Oldest first
};

[[nodiscard]] Answers& answers() {
    static Answers all;
    return all;
}

// Some drivers accept a size when they are opened and refuse the first frame.
[[nodiscard]] bool encodesAFrame(const SelectedVideoEncoder& encoder) {
    AVCodecContext* codec = encoder.context.get();
    FramePtr frame(av_frame_alloc());
    PacketPtr packet(av_packet_alloc());
    if (!frame || !packet) return false;
    frame->format = codec->pix_fmt;
    frame->width = codec->width;
    frame->height = codec->height;
    if (av_frame_get_buffer(frame.get(), 32) < 0) return false;
    const std::ptrdiff_t strides[4] = {frame->linesize[0], frame->linesize[1], frame->linesize[2], frame->linesize[3]};
    if (av_image_fill_black(frame->data, strides, codec->pix_fmt, AVCOL_RANGE_MPEG, frame->width, frame->height) < 0) return false;
    frame->pts = 0;
    if (avcodec_send_frame(codec, frame.get()) < 0 || avcodec_send_frame(codec, nullptr) < 0) return false;
    return avcodec_receive_packet(codec, packet.get()) == 0;
}

} // namespace

std::optional<std::string> knownEncoder(const EncoderQuestion& question) {
    Answers& all = answers();
    const std::scoped_lock lock(all.mutex);
    const auto it = std::find_if(all.list.begin(), all.list.end(), [&](const auto& a) { return a.first == question; });
    return it == all.list.end() ? std::nullopt : std::optional(it->second);
}

std::string findEncoder(const EncoderQuestion& question) {
    if (auto known = knownEncoder(question)) return *std::move(known);
    ExportSettings settings;
    settings.videoCodec = question.codec;
    settings.container = question.codec == VideoCodecPreference::ProRes ? ExportContainer::Mov : ExportContainer::Mp4;
    settings.width = question.size.width;
    settings.height = question.size.height;
    settings.frameRate = question.frameRate;
    settings.videoBitrateBps = bitrateForQuality(question.codec, question.size, question.frameRate, 60);
    std::string name;
    if (const auto encoder = HwSwEncoderSelector::openVideoEncoder(settings, 0); encoder && encodesAFrame(encoder.value())) {
        name = encoder->encoderName;
    }
    Answers& all = answers();
    const std::scoped_lock lock(all.mutex);
    if (all.list.size() >= kMaxAnswers) all.list.erase(all.list.begin());
    all.list.emplace_back(question, name);
    return name;
}

UnsupportedEncoderAdvice adviseUnsupportedEncoder(
    VideoCodecPreference requestedCodec,
    ExportContainer requestedContainer,
    PictureSize size,
    core::Rational frameRate,
    const std::vector<VideoCodecPreference>& availableAlternatives) {
    UnsupportedEncoderAdvice out;
    const std::string fpsText = formatFpsShort(frameRate);
    std::string msg = "This PC cannot encode ";
    msg += displayCodecName(requestedCodec);
    msg += " at ";
    msg += std::to_string(size.width);
    msg += " x ";
    msg += std::to_string(size.height);
    if (!fpsText.empty()) {
        msg += " and ";
        msg += fpsText;
        msg += " fps";
    }
    msg += ".";

    // Prefer widely compatible alternatives in deterministic order.
    constexpr std::array<VideoCodecPreference, 4> kOrder{
        VideoCodecPreference::H264,
        VideoCodecPreference::Hevc,
        VideoCodecPreference::ProRes,
        VideoCodecPreference::Av1,
    };
    std::vector<VideoCodecPreference> ordered;
    for (VideoCodecPreference candidate : kOrder) {
        if (candidate == requestedCodec || !isPreferredCodec(candidate)) {
            continue;
        }
        if (std::find(availableAlternatives.begin(), availableAlternatives.end(), candidate) !=
            availableAlternatives.end()) {
            ordered.push_back(candidate);
        }
    }

    if (!ordered.empty()) {
        const VideoCodecPreference best = ordered.front();
        out.suggestedCodec = best;
        out.suggestedContainer = (best == VideoCodecPreference::ProRes)
                                     ? ExportContainer::Mov
                                     : (requestedContainer == ExportContainer::Mov && best == VideoCodecPreference::Av1
                                            ? ExportContainer::Mp4
                                            : requestedContainer);
        msg += " Try ";
        for (std::size_t i = 0; i < ordered.size() && i < 2; ++i) {
            if (i > 0) {
                msg += " or ";
            }
            msg += displayCodecName(ordered[i]);
            if (ordered[i] == VideoCodecPreference::ProRes && requestedContainer != ExportContainer::Mov) {
                msg += " (MOV)";
            } else if (ordered[i] == VideoCodecPreference::Av1 && requestedContainer == ExportContainer::Mov) {
                msg += " (MP4)";
            }
        }
        msg += ", or choose a smaller resolution.";
    } else {
        msg += " Try a smaller resolution or lower frame rate.";
    }

    out.message = std::move(msg);
    return out;
}

} // namespace cutpro::export_engine
