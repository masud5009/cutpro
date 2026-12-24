#include <cutpro/export/pipeline/stock_media_writer.h>

#include <cutpro/export/encoders/hw_sw_encoder_selector.h>
#include <cutpro/export/pipeline/still_image_io.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>
#include <cutpro/render/stock/stock_renderer.h>

#include "mux_util.h"

#include <cmath>
#include <utility>

namespace cutpro::export_engine {

namespace {

[[nodiscard]] core::Unexpected stopped() {
    return core::Err(core::ErrorCode::InvalidState, "Stopped");
}

[[nodiscard]] core::Result<void> writeLoop(render::StockRenderer& renderer,
                                           const core::StockItem& item,
                                           core::StockSize size,
                                           const std::filesystem::path& path,
                                           const std::function<void(double)>& progress,
                                           const std::stop_token& stop) {
    const std::filesystem::path tempPath = makeTempSiblingPath(path);
    TempFileGuard guard(tempPath); // Outlives the muxer, which holds the file open
    const std::string url = toUtf8Path(tempPath);
    AVFormatContext* rawOut = nullptr;
    if (avformat_alloc_output_context2(&rawOut, nullptr, "mp4", url.c_str()) < 0 || rawOut == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "Could not create the video file writer");
    }
    FormatOutputPtr out(rawOut);

    ExportSettings settings;
    settings.width = size.width;
    settings.height = size.height;
    settings.frameRate = core::Rational{core::kStockFramesPerSecond, 1};
    settings.videoBitrateBps = 8'000'000ULL;
    settings.gopSize = 15; // Quick to scrub
    settings.includeAudio = false;
    auto encoder = HwSwEncoderSelector::openVideoEncoder(settings, out->oformat->flags);
    if (!encoder) {
        return core::Err(encoder.error().code, encoder.error().message);
    }
    AVCodecContext* codec = encoder->context.get();
    AVStream* stream = avformat_new_stream(out.get(), nullptr);
    if (stream == nullptr || avcodec_parameters_from_context(stream->codecpar, codec) < 0) {
        return core::Err(core::ErrorCode::InvalidState, "Could not create the video stream");
    }
    HwSwEncoderSelector::applyColorSpaceToParameters(settings.colorSpace, stream->codecpar);
    stream->time_base = codec->time_base;
    stream->avg_frame_rate = codec->framerate;
    stream->r_frame_rate = codec->framerate;

    const int w = static_cast<int>(size.width);
    const int h = static_cast<int>(size.height);
    const auto format = static_cast<AVPixelFormat>(encoder->pixelFormat);
    SwsContextPtr toYuv(sws_getContext(w, h, AV_PIX_FMT_RGBA, w, h, format, SWS_BILINEAR, nullptr, nullptr, nullptr));
    FramePtr frame(av_frame_alloc());
    PacketPtr packet(av_packet_alloc());
    if (!toYuv || !frame || !packet) {
        return core::Err(core::ErrorCode::InvalidState, "Could not prepare the video encoder");
    }
    const int* matrix = sws_getCoefficients(selectSwsMatrixTable(settings.colorSpace.matrix));
    (void)sws_setColorspaceDetails(toYuv.get(), matrix, 1, matrix, 0, 0, 1 << 16, 1 << 16);
    frame->format = format;
    frame->width = w;
    frame->height = h;
    frame->color_primaries = stream->codecpar->color_primaries;
    frame->color_trc = stream->codecpar->color_trc;
    frame->colorspace = stream->codecpar->color_space;
    frame->color_range = stream->codecpar->color_range;
    if (av_frame_get_buffer(frame.get(), 32) < 0) {
        return core::Err(core::ErrorCode::InvalidState, "Could not allocate a video frame");
    }
    if (const int rc = avio_open(&out->pb, url.c_str(), AVIO_FLAG_WRITE); rc < 0) {
        return core::Err(core::ErrorCode::IoError, "Could not write to the stock folder: " + avErrorStr(rc));
    }
    AvDictGuard options;
    (void)av_dict_set(&options.dict, "movflags", "+faststart", 0);
    if (const int rc = avformat_write_header(out.get(), &options.dict); rc < 0) {
        return core::Err(core::ErrorCode::IoError, "Could not start the video file: " + avErrorStr(rc));
    }

    const int frames = static_cast<int>(std::lround(item.seconds * core::kStockFramesPerSecond));
    for (int i = 0; i < frames; ++i) {
        if (stop.stop_requested()) {
            return stopped();
        }
        const auto picture = renderer.render(item, size.width, size.height, static_cast<double>(i) / frames);
        if (!picture) {
            return core::Err(picture.error().code, picture.error().message);
        }
        if (av_frame_make_writable(frame.get()) < 0) {
            return core::Err(core::ErrorCode::InvalidState, "Could not reuse a video frame");
        }
        const std::uint8_t* source[4] = {picture->pixels.data(), nullptr, nullptr, nullptr};
        const int strides[4] = {static_cast<int>(picture->strideBytes), 0, 0, 0};
        sws_scale(toYuv.get(), source, strides, 0, h, frame->data, frame->linesize);
        frame->pts = i;
        if (avcodec_send_frame(codec, frame.get()) < 0 || !drainPacketsToMuxer(out.get(), codec, stream, packet.get(), 1)) {
            return core::Err(core::ErrorCode::InvalidState, "Could not encode the stock video");
        }
        if (progress) {
            progress(static_cast<double>(i + 1) / (frames + 1));
        }
    }
    (void)avcodec_send_frame(codec, nullptr);
    if (!drainPacketsToMuxer(out.get(), codec, stream, packet.get(), 1)) {
        return core::Err(core::ErrorCode::InvalidState, "Could not encode the stock video");
    }
    if (const int rc = av_write_trailer(out.get()); rc < 0) {
        return core::Err(core::ErrorCode::IoError, "Could not finish the video file: " + avErrorStr(rc));
    }
    out.reset(); // Closes the file before it is renamed
    if (stop.stop_requested()) {
        return stopped();
    }
    if (!atomicMoveReplace(tempPath, path)) {
        return core::Err(core::ErrorCode::IoError, "Could not save the stock video");
    }
    guard.disarm();
    return core::Result<void>::ok();
}

} // namespace

std::filesystem::path stockFilePath(const std::filesystem::path& folder, const core::StockItem& item, core::StockShape shape) {
    std::string name(item.id);
    name += '_';
    name += core::stockShapeName(shape);
    name += item.kind == core::StockKind::Video ? ".mp4" : ".jpg";
    return folder / name;
}

core::Result<void> writeStockFile(const core::StockItem& item,
                                  core::StockSize size,
                                  const std::filesystem::path& path,
                                  const std::function<void(double)>& progress,
                                  std::stop_token stop) {
    if (path.empty() || size.width < 16 || size.height < 16 || size.width % 2 != 0 || size.height % 2 != 0) {
        return core::Err(core::ErrorCode::InvalidArgument, "A stock file needs a path and an even size");
    }
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    if (stop.stop_requested()) {
        return stopped();
    }
    auto context = render::RhiContext::createOffscreen();
    if (!context) {
        return core::Err(context.error().code, context.error().message);
    }
    render::TexturePool pool((*context)->rhi(), 48ULL * 1024ULL * 1024ULL);
    render::StockRenderer renderer(**context, pool);
    if (item.kind == core::StockKind::Video) {
        return writeLoop(renderer, item, size, path, progress, stop);
    }
    auto drawn = renderer.render(item, size.width, size.height, item.still);
    if (!drawn) {
        return core::Err(drawn.error().code, drawn.error().message);
    }
    ai::Picture picture;
    picture.width = drawn->width;
    picture.height = drawn->height;
    picture.rgba = std::move(drawn->pixels);
    if (auto saved = writeStillImage(picture, path, {.jpegQuality = 95}); !saved) {
        return saved;
    }
    if (progress) {
        progress(1.0);
    }
    return core::Result<void>::ok();
}

} // namespace cutpro::export_engine
