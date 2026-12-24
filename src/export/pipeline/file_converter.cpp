#include <cutpro/export/pipeline/file_converter.h>

#include <cutpro/core/model/project.h>
#include <cutpro/export/encoders/hw_sw_encoder_selector.h>
#include <cutpro/media/probe/media_prober.h>

#include "mux_util.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace cutpro::export_engine {

namespace fs = std::filesystem;

namespace {

struct FormatInDeleter {
    void operator()(AVFormatContext* ctx) const noexcept { avformat_close_input(&ctx); }
};
using FormatInputPtr = std::unique_ptr<AVFormatContext, FormatInDeleter>;

[[nodiscard]] bool sameFile(const fs::path& a, const fs::path& b) noexcept {
    std::error_code ec;
    return a == b || (fs::exists(b, ec) && fs::equivalent(a, b, ec));
}

[[nodiscard]] bool isOneOf(const std::string& name, std::initializer_list<std::string_view> list) noexcept {
    return std::find(list.begin(), list.end(), name) != list.end();
}

// One sequence with nothing but the file on it
[[nodiscard]] core::Result<std::shared_ptr<const core::SequenceSnapshot>> sequenceOf(const core::MediaAsset& asset) {
    const ExportSource source = sourceOf(asset, 0);
    const core::RationalTime length =
        std::max(asset.duration.rescaledTo(source.frameRate, core::RoundingMode::Floor), core::RationalTime{1, source.frameRate});
    core::Project project;
    project.assets.emplace(asset.id, asset);
    core::Sequence seq;
    seq.id = core::SequenceId{"main"};
    seq.frameRate = source.frameRate;
    if (asset.video.has_value()) {
        seq.width = source.width;
        seq.height = source.height;
    }
    const auto add = [&](const char* id, core::TrackType type) {
        core::Track track;
        track.id = core::TrackId{id};
        track.type = type;
        core::Clip clip;
        clip.id = core::ClipId{std::string("clip_") + id};
        clip.source = core::MediaClipSource{asset.id};
        clip.timelineStart = core::RationalTime{0, source.frameRate};
        clip.sourceIn = core::RationalTime{0, source.frameRate};
        clip.duration = length;
        track.clips.push_back(std::move(clip));
        seq.tracks.push_back(std::move(track));
    };
    if (asset.video.has_value()) add("video", core::TrackType::Video);
    if (asset.audio.has_value()) add("audio", core::TrackType::Audio);
    project.activeSequenceId = seq.id;
    project.sequences.emplace(seq.id, std::move(seq));
    return core::SequenceSnapshot::create(project, core::SequenceId{"main"}, 1);
}

} // namespace

core::Result<core::MediaAsset> probeForConversion(const fs::path& file) {
    auto info = media::MediaProber::probeFile(file, core::AssetId{"file"});
    if (!info) return core::Err(info.error().code, info.error().message);
    core::MediaAsset asset = std::move(info->asset);
    if (asset.kind == core::MediaKind::Image || (!asset.video.has_value() && !asset.audio.has_value()) ||
        asset.duration.toSecondsDouble() <= 0.0) {
        return core::Err(core::ErrorCode::InvalidArgument, "This is not a video or sound file");
    }
    return asset;
}

ExportSource sourceOf(const core::MediaAsset& asset, std::uint64_t fileBytes) noexcept {
    ExportSource s;
    s.seconds = asset.duration.toSecondsDouble();
    if (asset.video.has_value()) {
        const bool turned = std::abs(asset.video->rotationDegrees % 180) >= 45;
        s.width = std::max(2U, turned ? asset.video->height : asset.video->width);
        s.height = std::max(2U, turned ? asset.video->width : asset.video->height);
        s.frameRate = usualFrameRate(asset.video->nominalFps);
        const std::string& codec = asset.video->codecName;
        s.videoCodec = codec == "hevc" ? VideoCodecPreference::Hevc : (codec == "av1" ? VideoCodecPreference::Av1 : VideoCodecPreference::H264);
        // Older and editing codecs need far more bits, so their bitrate says little about the picture
        if (s.seconds > 0.0 && isOneOf(codec, {"h264", "hevc", "av1", "vp9"})) {
            s.videoBitrateBps = static_cast<std::uint64_t>(static_cast<double>(fileBytes) * 8.0 / s.seconds);
        }
    }
    return s;
}

bool canCopyStreams(const core::MediaAsset& asset, ExportContainer container) noexcept {
    const bool mov = container == ExportContainer::Mov;
    if (!mov && container != ExportContainer::Mp4) return false;
    if (!asset.video.has_value()) return false;
    const std::string& video = asset.video->codecName;
    if (!isOneOf(video, {"h264", "hevc", "mpeg4"}) && !(mov && isOneOf(video, {"prores", "mjpeg", "dnxhd"})) && !(!mov && video == "av1")) {
        return false;
    }
    if (!asset.audio.has_value()) return true;
    const std::string& audio = asset.audio->codecName;
    return isOneOf(audio, {"aac", "mp3", "ac3", "alac"}) || (mov && audio.starts_with("pcm_s"));
}

core::Result<ExportResult> copyStreams(const fs::path& input, const fs::path& output, ExportContainer container,
                                       const ExportProgressCallback& onProgress, std::stop_token stopToken) {
    if (input.empty() || output.empty() || sameFile(input, output)) {
        return core::Err(core::ErrorCode::InvalidArgument, "Choose another name for the new file");
    }
    AVFormatContext* rawIn = nullptr;
    if (const int rc = avformat_open_input(&rawIn, toUtf8Path(input).c_str(), nullptr, nullptr); rc < 0) {
        return core::Err(core::ErrorCode::IoError, "The file cannot be opened: " + avErrorStr(rc));
    }
    const FormatInputPtr in(rawIn);
    if (const int rc = avformat_find_stream_info(in.get(), nullptr); rc < 0) {
        return core::Err(core::ErrorCode::ParseError, "The file cannot be read: " + avErrorStr(rc));
    }

    std::error_code ec;
    if (output.has_parent_path()) fs::create_directories(output.parent_path(), ec);
    const fs::path tempPath = makeTempSiblingPath(output);
    TempFileGuard guard(tempPath);
    const std::string url = toUtf8Path(tempPath);
    AVFormatContext* rawOut = nullptr;
    if (avformat_alloc_output_context2(&rawOut, nullptr, muxerFormatName(container), url.c_str()) < 0 || rawOut == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "Could not create the file writer");
    }
    FormatOutputPtr out(rawOut);

    std::vector<int> target(in->nb_streams, -1);
    const int video = av_find_best_stream(in.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    const int audio = av_find_best_stream(in.get(), AVMEDIA_TYPE_AUDIO, -1, video, nullptr, 0);
    for (const int index : {video, audio}) {
        if (index < 0) continue;
        const AVStream* from = in->streams[index];
        AVStream* to = avformat_new_stream(out.get(), nullptr);
        if (to == nullptr || avcodec_parameters_copy(to->codecpar, from->codecpar) < 0) {
            return core::Err(core::ErrorCode::InvalidState, "Could not copy a stream");
        }
        to->codecpar->codec_tag = 0; // The tag of the old container may not exist in the new one
        HwSwEncoderSelector::applyCodecTag(to->codecpar);
        to->time_base = from->time_base;
        to->avg_frame_rate = from->avg_frame_rate;
        to->sample_aspect_ratio = from->sample_aspect_ratio;
        target[static_cast<std::size_t>(index)] = to->index;
    }
    if (out->nb_streams == 0) {
        return core::Err(core::ErrorCode::InvalidArgument, "This is not a video or sound file");
    }
    if (const int rc = avio_open(&out->pb, url.c_str(), AVIO_FLAG_WRITE); rc < 0) {
        return core::Err(core::ErrorCode::IoError, "The new file cannot be written: " + avErrorStr(rc));
    }
    AvDictGuard options;
    (void)av_dict_set(&options.dict, "movflags", "+faststart", 0);
    if (const int rc = avformat_write_header(out.get(), &options.dict); rc < 0) {
        return core::Err(core::ErrorCode::InvalidState, "The streams do not fit into this format: " + avErrorStr(rc));
    }

    const PacketPtr packet(av_packet_alloc());
    ExportResult result;
    double reported = -1.0;
    for (;;) {
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::InvalidState, "Export cancelled");
        }
        const int rc = av_read_frame(in.get(), packet.get());
        if (rc == AVERROR_EOF) break;
        if (rc < 0) return core::Err(core::ErrorCode::IoError, "The file cannot be read: " + avErrorStr(rc));
        const int from = packet->stream_index;
        const int to = from < static_cast<int>(target.size()) ? target[static_cast<std::size_t>(from)] : -1;
        if (to < 0) {
            av_packet_unref(packet.get());
            continue;
        }
        const AVRational base = in->streams[from]->time_base;
        if (from == video) ++result.encodedVideoFrames;
        if (onProgress && in->duration > 0 && packet->pts != AV_NOPTS_VALUE) {
            const double at = std::clamp(static_cast<double>(packet->pts) * av_q2d(base) * AV_TIME_BASE / static_cast<double>(in->duration), 0.0, 0.99);
            if (at - reported >= 0.01) {
                reported = at;
                ExportProgress p;
                p.phase = ExportPhase::Encoding;
                p.progress01 = at;
                onProgress(p);
            }
        }
        packet->stream_index = to;
        packet->pos = -1;
        av_packet_rescale_ts(packet.get(), base, out->streams[to]->time_base);
        if (const int wrote = av_interleaved_write_frame(out.get(), packet.get()); wrote < 0) {
            return core::Err(core::ErrorCode::IoError, "The new file cannot be written: " + avErrorStr(wrote));
        }
    }
    if (const int rc = av_write_trailer(out.get()); rc < 0) {
        return core::Err(core::ErrorCode::IoError, "The new file cannot be finished: " + avErrorStr(rc));
    }
    out.reset();
    if (!atomicMoveReplace(tempPath, output)) {
        return core::Err(core::ErrorCode::IoError, "The new file cannot be saved");
    }
    guard.disarm();
    result.outputPath = output;
    result.videoEncoderName = "copy";
    result.audioEncoderName = "copy";
    result.fileBytes = fs::file_size(output, ec);
    return result;
}

core::Result<ExportResult> convertFile(const core::MediaAsset& asset, const fs::path& output, const ExportOptions& options,
                                       const ExportProgressCallback& onProgress, std::stop_token stopToken) {
    if (output.empty() || sameFile(asset.filePath, output)) {
        return core::Err(core::ErrorCode::InvalidArgument, "Choose another name for the new file");
    }
    const ExportOptions picked = normalized(options);
    if (picked.audioOnly() && !asset.audio.has_value()) {
        return core::Err(core::ErrorCode::InvalidArgument, "This video has no sound");
    }
    if (!picked.audioOnly() && !asset.video.has_value()) {
        return core::Err(core::ErrorCode::InvalidArgument, "This file has no picture. Choose M4A or WAV");
    }
    std::error_code ec;
    const std::uint64_t bytes = fs::file_size(asset.filePath, ec);
    if (ec) return core::Err(core::ErrorCode::IoError, "The file is no longer there");
    auto settings = resolveExport(picked, sourceOf(asset, bytes));
    if (!settings) return core::Err(settings.error().code, settings.error().message);
    settings->outputPath = output;
    settings->includeAudio = settings->includeAudio && asset.audio.has_value();
    const auto snapshot = sequenceOf(asset);
    if (!snapshot) return core::Err(snapshot.error().code, snapshot.error().message);
    return ExportSession::run(*snapshot.value(), settings.value(), onProgress, stopToken);
}

} // namespace cutpro::export_engine
