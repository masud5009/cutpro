#include <cutpro/export/encoders/encoder_support.h>

#include <cutpro/export/encoders/hw_sw_encoder_selector.h>

#include "../pipeline/mux_util.h"

#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>

namespace cutpro::export_engine {

namespace {

constexpr std::size_t kMaxAnswers = 256;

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

} // namespace cutpro::export_engine
