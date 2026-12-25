#include "app_workspace.h"

#include "ffmpeg_raii.h"

#include <cutpro/core/jobs/memory_pressure.h>
#include <cutpro/core/math/log_color_space.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/core/timeline/span_fingerprint.h>
#include <cutpro/core/timeline/timeline_ops.h>
#include <cutpro/export/pipeline/export_session.h>
#include <cutpro/export/pipeline/preview_render.h>
#include <cutpro/media/cache/thumbnail_cache.h>
#include <cutpro/media/decode/video_decoder.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <QCoreApplication>
#include <QUrl>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace cutpro::app {
namespace {

namespace fs = std::filesystem;

bool pumpUntil(const std::function<bool()>& done, int timeoutMs = 60000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

[[nodiscard]] QUrl toFileUrl(const fs::path& p) {
    return QUrl::fromLocalFile(QString::fromStdU16String(p.u16string()));
}

// Encodes a 10-bit `YUV420P10LE` lossless FFV1 `.mkv` video with optional container metadata tags
// and configurable YUV range, so P010 camera-log pipelines, auto-detection, proxies, preview
// renders, scopes, colour matching, freeze frames, and export can be verified end-to-end.
bool writeSynthetic10BitLogVideoMkv(
    const fs::path& path,
    int width,
    int height,
    int frameCount,
    bool fullRange,
    AVColorTransferCharacteristic trc,
    const std::vector<std::pair<std::string, std::string>>& containerMetadata,
    const std::function<core::Vec3(int frameIdx, float u, float v)>& encodedRgbFn) {
    std::error_code ec;
    if (const auto parent = path.parent_path(); !parent.empty()) {
        fs::create_directories(parent, ec);
    }

    const std::string url = media::ffmpeg::pathToUtf8Url(path);
    AVFormatContext* rawOut = nullptr;
    if (avformat_alloc_output_context2(&rawOut, nullptr, "matroska", url.c_str()) < 0 ||
        rawOut == nullptr) {
        return false;
    }
    media::ffmpeg::FormatOutputPtr outCtx(rawOut);

    for (const auto& [k, v] : containerMetadata) {
        av_dict_set(&outCtx->metadata, k.c_str(), v.c_str(), 0);
    }

    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_FFV1);
    if (codec == nullptr) {
        return false;
    }
    AVStream* stream = avformat_new_stream(outCtx.get(), nullptr);
    if (stream == nullptr) {
        return false;
    }

    media::ffmpeg::CodecContextPtr enc(avcodec_alloc_context3(codec));
    if (!enc) {
        return false;
    }
    enc->width = width;
    enc->height = height;
    enc->time_base = AVRational{1, 30};
    enc->framerate = AVRational{30, 1};
    enc->pix_fmt = AV_PIX_FMT_YUV420P10LE;
    enc->color_primaries = AVCOL_PRI_BT709;
    enc->color_trc = trc;
    enc->colorspace = AVCOL_SPC_BT709;
    enc->color_range = fullRange ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    if ((outCtx->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
        enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    if (avcodec_open2(enc.get(), codec, nullptr) < 0 ||
        avcodec_parameters_from_context(stream->codecpar, enc.get()) < 0) {
        return false;
    }
    stream->time_base = enc->time_base;
    stream->avg_frame_rate = enc->framerate;
    stream->r_frame_rate = enc->framerate;

    if ((outCtx->oformat->flags & AVFMT_NOFILE) == 0 &&
        avio_open(&outCtx->pb, url.c_str(), AVIO_FLAG_WRITE) < 0) {
        return false;
    }
    if (avformat_write_header(outCtx.get(), nullptr) < 0) {
        return false;
    }

    media::ffmpeg::FramePtr frame = media::ffmpeg::makeFrame();
    frame->format = enc->pix_fmt;
    frame->width = width;
    frame->height = height;
    frame->color_range = enc->color_range;
    frame->colorspace = enc->colorspace;
    if (av_frame_get_buffer(frame.get(), 32) < 0) {
        return false;
    }
    media::ffmpeg::PacketPtr pkt = media::ffmpeg::makePacket();

    auto drain = [&]() {
        while (avcodec_receive_packet(enc.get(), pkt.get()) == 0) {
            pkt->stream_index = stream->index;
            av_packet_rescale_ts(pkt.get(), enc->time_base, stream->time_base);
            (void)av_interleaved_write_frame(outCtx.get(), pkt.get());
            av_packet_unref(pkt.get());
        }
    };

    constexpr double kKr = 0.2126;
    constexpr double kKb = 0.0722;
    constexpr double kKg = 1.0 - kKr - kKb;
    auto clamp10 = [](double v) noexcept -> std::uint16_t {
        return static_cast<std::uint16_t>(std::clamp(std::llround(v), 0LL, 1023LL));
    };

    for (int fi = 0; fi < frameCount; ++fi) {
        if (av_frame_make_writable(frame.get()) < 0) {
            return false;
        }
        for (int y = 0; y < height; ++y) {
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
            auto* rowY = reinterpret_cast<std::uint16_t*>(frame->data[0] + y * frame->linesize[0]);
            for (int x = 0; x < width; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
                const core::Vec3 rgb = encodedRgbFn(fi, u, v);
                const double r = std::clamp(static_cast<double>(rgb.x), 0.0, 1.0);
                const double g = std::clamp(static_cast<double>(rgb.y), 0.0, 1.0);
                const double b = std::clamp(static_cast<double>(rgb.z), 0.0, 1.0);
                const double yn = kKr * r + kKg * g + kKb * b;
                rowY[x] = fullRange ? clamp10(yn * 1023.0) : clamp10(64.0 + yn * 876.0);
            }
        }
        for (int cy = 0; cy < height / 2; ++cy) {
            const float v = (static_cast<float>(cy * 2 + 1)) / static_cast<float>(height);
            auto* rowU = reinterpret_cast<std::uint16_t*>(frame->data[1] + cy * frame->linesize[1]);
            auto* rowV = reinterpret_cast<std::uint16_t*>(frame->data[2] + cy * frame->linesize[2]);
            for (int cx = 0; cx < width / 2; ++cx) {
                const float u = (static_cast<float>(cx * 2 + 1)) / static_cast<float>(width);
                const core::Vec3 rgb = encodedRgbFn(fi, u, v);
                const double r = std::clamp(static_cast<double>(rgb.x), 0.0, 1.0);
                const double g = std::clamp(static_cast<double>(rgb.y), 0.0, 1.0);
                const double b = std::clamp(static_cast<double>(rgb.z), 0.0, 1.0);
                const double yn = kKr * r + kKg * g + kKb * b;
                const double cb = (b - yn) / (2.0 * (1.0 - kKb));
                const double cr = (r - yn) / (2.0 * (1.0 - kKr));
                rowU[cx] = fullRange ? clamp10(512.0 + cb * 1023.0) : clamp10(512.0 + cb * 896.0);
                rowV[cx] = fullRange ? clamp10(512.0 + cr * 1023.0) : clamp10(512.0 + cr * 896.0);
            }
        }
        frame->pts = fi;
        frame->duration = 1;
        if (avcodec_send_frame(enc.get(), frame.get()) < 0) {
            return false;
        }
        drain();
    }
    if (avcodec_send_frame(enc.get(), nullptr) < 0) {
        return false;
    }
    drain();
    (void)av_write_trailer(outCtx.get());
    if ((outCtx->oformat->flags & AVFMT_NOFILE) == 0 && outCtx->pb != nullptr) {
        avio_closep(&outCtx->pb);
    }
    return true;
}

// Scene-linear test pattern with shadows, 18% grey, warm portrait tone, and bright sky highlights,
// encoded into any camera log profile's gamut + log curve (or directly into Rec.709).
[[nodiscard]] core::Vec3 sceneLinearAt(float u, float v) noexcept {
    if (v < 0.35f) {
        return core::Vec3{0.25f + 0.65f * u, 0.32f + 0.58f * u, 0.42f + 0.48f * u};
    }
    if (v < 0.70f) {
        // Central neutral 18% middle grey band for exact photometric verification
        return core::Vec3{0.18f, 0.18f, 0.18f};
    }
    return core::Vec3{0.28f * (0.4f + u), 0.19f * (0.4f + u), 0.14f * (0.4f + u)};
}

// Inverse of `gamutToRec709Matrix` for encoding linear BT.709 test colours into camera wide gamut.
[[nodiscard]] core::Mat3 invertMat3(const core::Mat3& a) noexcept {
    const float* m = a.m.data();
    const float c00 = m[4] * m[8] - m[5] * m[7];
    const float c01 = -(m[3] * m[8] - m[5] * m[6]);
    const float c02 = m[3] * m[7] - m[4] * m[6];
    const float c10 = -(m[1] * m[8] - m[2] * m[7]);
    const float c11 = m[0] * m[8] - m[2] * m[6];
    const float c12 = -(m[0] * m[7] - m[1] * m[6]);
    const float c20 = m[1] * m[5] - m[2] * m[4];
    const float c21 = -(m[0] * m[5] - m[2] * m[3]);
    const float c22 = m[0] * m[4] - m[1] * m[3];
    const float det = m[0] * c00 + m[1] * c01 + m[2] * c02;
    const float inv = 1.0f / det;
    return core::Mat3{{
        c00 * inv, c10 * inv, c20 * inv,
        c01 * inv, c11 * inv, c21 * inv,
        c02 * inv, c12 * inv, c22 * inv,
    }};
}

[[nodiscard]] core::Vec3 encodeSceneToLog(const core::Vec3& lin709,
                                          core::InputColorProfile profile) noexcept {
    const core::Mat3 toCam = invertMat3(core::gamutToRec709Matrix(profile));
    const core::Vec3 linCam = toCam.multiply(lin709);
    return core::encodeLinearToLogCurve(profile, linCam);
}

[[nodiscard]] double meanAbsImageDiff(const render::ReadbackRgbaFrame& a,
                                      const render::ReadbackRgbaFrame& b) {
    if (a.width != b.width || a.height != b.height || a.width == 0 || a.height == 0) {
        return 255.0;
    }
    double sum = 0.0;
    for (std::uint32_t y = 0; y < a.height; ++y) {
        for (std::uint32_t x = 0; x < a.width; ++x) {
            const auto pa = a.pixelAt(x, y);
            const auto pb = b.pixelAt(x, y);
            sum += (std::abs(static_cast<int>(pa[0]) - static_cast<int>(pb[0])) +
                    std::abs(static_cast<int>(pa[1]) - static_cast<int>(pb[1])) +
                    std::abs(static_cast<int>(pa[2]) - static_cast<int>(pb[2]))) /
                   3.0;
        }
    }
    return sum / static_cast<double>(static_cast<std::size_t>(a.width) * a.height);
}

class LogColorAppTest : public ::testing::Test {
protected:
    void SetUp() override {
        tempRoot_ = fs::temp_directory_path() /
                    ("cutpro_log_app_" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(tempRoot_);
    }

    void TearDown() override {
        std::error_code ec;
        fs::remove_all(tempRoot_, ec);
    }

    fs::path tempRoot_;
};

TEST_F(LogColorAppTest, MetadataAutoDetectionMultiFileAndMultiClipSingleStepUndoAndSaveLoad) {
    const fs::path vlogFile = tempRoot_ / "tagged_vlog.mkv";
    const fs::path untaggedLogA = tempRoot_ / "untagged_slog_a.mkv";
    const fs::path untaggedLogB = tempRoot_ / "untagged_slog_b.mkv";

    // File 1 carries explicit Panasonic camera metadata (`<ClipMain><Gamma>V-Log</Gamma></ClipMain>`)
    ASSERT_TRUE(writeSynthetic10BitLogVideoMkv(
        vlogFile,
        320,
        180,
        12,
        false,
        AVCOL_TRC_UNSPECIFIED,
        {{"com.panasonic.Semi-Pro.metadata.xml", "<ClipMain><Gamma>V-Log</Gamma></ClipMain>"}},
        [](int, float u, float v) {
            return encodeSceneToLog(sceneLinearAt(u, v), core::InputColorProfile::PanasonicVLog);
        }));

    // Files 2 & 3 carry NO log metadata (even though pixels are flat S-Log3) -> MUST stay Rec.709!
    for (const fs::path& p : {untaggedLogA, untaggedLogB}) {
        ASSERT_TRUE(writeSynthetic10BitLogVideoMkv(
            p,
            320,
            180,
            12,
            false,
            AVCOL_TRC_BT709,
            {},
            [](int, float u, float v) {
                return encodeSceneToLog(
                    sceneLinearAt(u, v), core::InputColorProfile::SonySLog3SGamut3Cine);
            }));
    }

    AppWorkspace ws(tempRoot_ / "appdata");
    ws.mediaBin()->setProxyMode(0);
    ws.mediaBin()->importFilePaths({
        QString::fromStdU16String(vlogFile.u16string()),
        QString::fromStdU16String(untaggedLogA.u16string()),
        QString::fromStdU16String(untaggedLogB.u16string()),
    });
    ASSERT_TRUE(pumpUntil([&] {
        return ws.mediaBin()->rowCount() == 3 && !ws.mediaBin()->busyImporting();
    }));

    const auto& ids = ws.mediaBin()->assetIds();
    ASSERT_EQ(ids.size(), 3U);
    const core::MediaAsset& aVlog = ws.project()->project().assets.at(ids[0]);
    const core::MediaAsset& aUntagged1 = ws.project()->project().assets.at(ids[1]);
    const core::MediaAsset& aUntagged2 = ws.project()->project().assets.at(ids[2]);

    // Auto-detected V-Log vs conservative Rec.709 default when metadata does not state log
    EXPECT_EQ(aVlog.video->detectedColorProfile, core::InputColorProfile::PanasonicVLog);
    EXPECT_EQ(core::resolveAssetInputColorProfile(aVlog), core::InputColorProfile::PanasonicVLog);
    EXPECT_EQ(aUntagged1.video->detectedColorProfile, core::InputColorProfile::Rec709);
    EXPECT_EQ(core::resolveAssetInputColorProfile(aUntagged1), core::InputColorProfile::Rec709);
    EXPECT_EQ(aUntagged2.video->detectedColorProfile, core::InputColorProfile::Rec709);

    // Multi-file profile assignment from MediaBrowserModel in ONE undo step
    ws.mediaBrowser()->select(QStringLiteral("file:") + QString::fromStdString(ids[1].value()));
    ws.mediaBrowser()->select(
        QStringLiteral("file:") + QString::fromStdString(ids[2].value()), /*add=*/true);
    EXPECT_EQ(ws.mediaBrowser()->selectedVisualFiles(), 2);

    ASSERT_TRUE(ws.mediaBrowser()->setSelectionInputColorProfile(
        QStringLiteral("sony_slog3_sgamut3_cine")));
    EXPECT_EQ(ws.project()->project().assets.at(ids[1]).inputColorProfile,
              core::InputColorProfile::SonySLog3SGamut3Cine);
    EXPECT_EQ(ws.project()->project().assets.at(ids[2]).inputColorProfile,
              core::InputColorProfile::SonySLog3SGamut3Cine);

    // Single undo step reverts BOTH files at once; single redo restores BOTH at once!
    ws.project()->undo();
    EXPECT_EQ(ws.project()->project().assets.at(ids[1]).inputColorProfile,
              core::InputColorProfile::Auto);
    EXPECT_EQ(ws.project()->project().assets.at(ids[2]).inputColorProfile,
              core::InputColorProfile::Auto);
    ws.project()->redo();
    EXPECT_EQ(ws.project()->project().assets.at(ids[1]).inputColorProfile,
              core::InputColorProfile::SonySLog3SGamut3Cine);
    EXPECT_EQ(ws.project()->project().assets.at(ids[2]).inputColorProfile,
              core::InputColorProfile::SonySLog3SGamut3Cine);

    // Place 2 clips on timeline and apply multi-clip override, exposure EV & compare switch
    ASSERT_TRUE(ws.timeline()->addAssetToTimeline(
        QString::fromStdString(ids[1].value()), QString(), -1.0));
    const QString clipId1 = ws.timeline()->selectedClipId();
    ASSERT_TRUE(ws.timeline()->addAssetToTimeline(
        QString::fromStdString(ids[2].value()), QString(), -1.0));
    const QString clipId2 = ws.timeline()->selectedClipId();
    ws.timeline()->selectClips(QStringList{clipId1, clipId2});
    EXPECT_EQ(ws.inspector()->inputColorClipCount(), 2);

    ws.inspector()->setClipInputColorChoice(QStringLiteral("canon_log2"));
    ws.inspector()->beginInputColorDrag();
    ws.inspector()->setClipInputColorExposureEv(0.4);
    ws.inspector()->setClipInputColorExposureEv(0.9);
    ws.inspector()->setClipInputColorExposureEv(1.2);
    ws.inspector()->endInputColorDrag();
    ws.inspector()->setClipInputColorEnabled(false);
    EXPECT_FALSE(ws.inspector()->clipInputColorEnabled());
    EXPECT_TRUE(ws.inspector()->clipInputColorHasLog()); // Stays true while comparing!

    // Verify 3 distinct single-step undos across both clips:
    // 1) Undo compare bypass -> enabled=true, exposureEv=1.2 across both clips
    ws.project()->undo();
    EXPECT_TRUE(ws.inspector()->clipInputColorEnabled());
    EXPECT_NEAR(ws.inspector()->clipInputColorExposureEv(), 1.2, 1e-4);
    // 2) Undo coalesced exposure drag -> exposureEv=0.0 across both clips in one step
    ws.project()->undo();
    EXPECT_NEAR(ws.inspector()->clipInputColorExposureEv(), 0.0, 1e-4);
    EXPECT_EQ(ws.inspector()->clipInputColorChoice(), QStringLiteral("canon_log2"));
    // 3) Undo multi-clip override -> choice="media" across both clips in one step
    ws.project()->undo();
    EXPECT_EQ(ws.inspector()->clipInputColorChoice(), QStringLiteral("media"));
    // Redo all 3 steps back before saving
    ws.project()->redo();
    ws.project()->redo();
    ws.project()->redo();

    // Save project & reload into a fresh workspace
    const fs::path projPath = tempRoot_ / "saved_log_project.cutpro";
    ASSERT_TRUE(ws.project()->saveProjectAsUrl(toFileUrl(projPath)));

    {
        AppWorkspace loadedWs(tempRoot_ / "appdata_loaded");
        ASSERT_TRUE(loadedWs.project()->openProjectUrl(toFileUrl(projPath)));
        EXPECT_EQ(loadedWs.project()->project().assets.at(ids[0]).video->detectedColorProfile,
                  core::InputColorProfile::PanasonicVLog);
        EXPECT_EQ(loadedWs.project()->project().assets.at(ids[1]).inputColorProfile,
                  core::InputColorProfile::SonySLog3SGamut3Cine);

        loadedWs.timeline()->selectClips(QStringList{clipId1, clipId2});
        EXPECT_EQ(loadedWs.inspector()->clipInputColorChoice(), QStringLiteral("canon_log2"));
        EXPECT_NEAR(loadedWs.inspector()->clipInputColorExposureEv(), 1.2, 1e-4);
        EXPECT_FALSE(loadedWs.inspector()->clipInputColorEnabled());
        loadedWs.shutdown();
    }
    ws.shutdown();
}

TEST_F(LogColorAppTest, PreviewExportProxyThumbnailsScopesColorMatchFreezeAndInvalidationAgree) {
    // Build a Full-Range 10-bit Sony S-Log3 / S-Gamut3.Cine video and a native Rec.709 reference
    // video of the exact same scene so we verify Full->Limited proxy normalization and single
    // conversion across every subsystem!
    const fs::path slogPath = tempRoot_ / "slog3_scene.mkv";
    const fs::path rec709Path = tempRoot_ / "rec709_scene.mkv";

    const std::string sonyXml = R"(<NonRealTimeMeta>
      <Item name="CaptureGammaEquation" value="s-log3"/>
      <Item name="CaptureColorPrimaries" value="s-gamut3.cine"/>
    </NonRealTimeMeta>)";

    ASSERT_TRUE(writeSynthetic10BitLogVideoMkv(
        slogPath,
        1280,
        720,
        18,
        /*fullRange=*/true,
        AVCOL_TRC_UNSPECIFIED,
        {{"xml", sonyXml}},
        [](int, float u, float v) {
            return encodeSceneToLog(
                sceneLinearAt(u, v), core::InputColorProfile::SonySLog3SGamut3Cine);
        }));

    ASSERT_TRUE(writeSynthetic10BitLogVideoMkv(
        rec709Path,
        1280,
        720,
        18,
        /*fullRange=*/false,
        AVCOL_TRC_BT709,
        {},
        [](int, float u, float v) {
            const core::Vec3 lin = sceneLinearAt(u, v);
            const core::Vec3 rolled = core::applyHighlightRollOff(lin);
            return core::encodeRec709Oetf(rolled);
        }));

    // 1. ThumbnailCache converts log once (never raw flat log)
    {
        const core::RationalTime midPts{5, core::kRate30};
        const auto rawThumb = media::ThumbnailCache::extractThumbnail(
            slogPath, midPts, 160, 90, {}, core::InputColorProfile::Rec709);
        const auto convThumb = media::ThumbnailCache::extractThumbnail(
            slogPath, midPts, 160, 90, {}, core::InputColorProfile::SonySLog3SGamut3Cine);
        const auto refThumb = media::ThumbnailCache::extractThumbnail(
            rec709Path, midPts, 160, 90, {}, core::InputColorProfile::Rec709);
        ASSERT_TRUE(rawThumb.hasValue());
        ASSERT_TRUE(convThumb.hasValue());
        ASSERT_TRUE(refThumb.hasValue());

        // Compare top highlight band (`y = height / 6`): raw log is compressed/flat compared to
        // converted Rec.709, while converted log thumbnail matches native Rec.709 thumbnail!
        const std::uint32_t sampleX = convThumb.value()->width / 2U;
        const std::uint32_t sampleY = convThumb.value()->height / 6U;
        const std::size_t off =
            (static_cast<std::size_t>(sampleY) * convThumb.value()->width + sampleX) * 4U;
        const int convR = convThumb.value()->rgbaPixels[off + 0];
        const int refR = refThumb.value()->rgbaPixels[off + 0];
        const int rawR = rawThumb.value()->rgbaPixels[off + 0];
        EXPECT_NEAR(convR, refR, 4);
        EXPECT_GT(std::abs(convR - rawR), 20);
    }

    AppWorkspace ws(tempRoot_ / "appdata_pipeline");
    ws.mediaBin()->setProxyMode(0);
    ws.playback()->setAutoQuality(false);
    ws.playback()->setPreviewScaleIndex(0); // Full resolution preview

    ws.mediaBin()->importFilePaths({
        QString::fromStdU16String(slogPath.u16string()),
        QString::fromStdU16String(rec709Path.u16string()),
    });
    ASSERT_TRUE(pumpUntil([&] {
        return ws.mediaBin()->rowCount() == 2 && !ws.mediaBin()->busyImporting();
    }));

    const core::AssetId slogAssetId = ws.mediaBin()->assetIds()[0];
    const core::AssetId rec709AssetId = ws.mediaBin()->assetIds()[1];
    EXPECT_EQ(ws.project()->project().assets.at(slogAssetId).video->detectedColorProfile,
              core::InputColorProfile::SonySLog3SGamut3Cine);

    // Place S-Log3 clip at 0.0s and Rec.709 reference clip right after it
    ASSERT_TRUE(ws.timeline()->addAssetToTimeline(
        QString::fromStdString(slogAssetId.value()), QString(), 0.0));
    const QString slogClipQId = ws.timeline()->selectedClipId();
    ASSERT_TRUE(ws.timeline()->addAssetToTimeline(
        QString::fromStdString(rec709AssetId.value()), QString(), -1.0));
    const QString refClipQId = ws.timeline()->selectedClipId();

    // Seek inside S-Log3 clip (`t = 0.20s`, frame 6) and wait for preview frame
    ws.playback()->seekSeconds(0.20);
    ASSERT_TRUE(pumpUntil([&] {
        const auto d = ws.playback()->latestFrameDescriptor();
        return d != nullptr && !d->layers.empty() && d->layers[0].inputColor.has_value();
    }));

    auto rhiRes = render::RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    render::TexturePool texPool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    render::Compositor comp(*rhiRes.value(), texPool);

    const auto origPreviewDesc = ws.playback()->latestFrameDescriptor();
    ASSERT_NE(origPreviewDesc, nullptr);
    const auto origPreviewImg = comp.renderToRgba8(*origPreviewDesc);
    ASSERT_TRUE(origPreviewImg.hasValue());

    // Middle-grey band (`y = 50%`) must match 18% grey in BT.709 (`~110 / 255`), NOT double-converted (`~156 / 255`)
    const auto midGreyPx =
        origPreviewImg->pixelAt(origPreviewImg->width / 2U, origPreviewImg->height / 2U);
    const int expectedGrey8 = static_cast<int>(std::lround(core::encodeRec709Oetf(0.18f) * 255.0f));
    EXPECT_NEAR(static_cast<int>(midGreyPx[0]), expectedGrey8, 3);
    EXPECT_NEAR(static_cast<int>(midGreyPx[1]), expectedGrey8, 3);
    EXPECT_NEAR(static_cast<int>(midGreyPx[2]), expectedGrey8, 3);

    // 2. ScopesController evaluates the converted Rec.709 signal once
    ws.scopes()->setPanelVisible(true);
    const std::uint64_t scopesBefore = ws.scopes()->evaluatedFramesCount();
    ws.scopes()->requestRefresh();
    ASSERT_TRUE(pumpUntil([&] { return ws.scopes()->evaluatedFramesCount() > scopesBefore; }));
    const auto scopeData = ws.scopes()->latestScopeData();
    ASSERT_NE(scopeData, nullptr);
    std::uint32_t peakLumaBin = 0;
    std::uint32_t peakCount = 0;
    for (std::uint32_t b = 0; b < 256U; ++b) {
        if (scopeData->histCountLuma[b] > peakCount) {
            peakCount = scopeData->histCountLuma[b];
            peakLumaBin = b;
        }
    }
    // Largest uniform band in `sceneLinearAt` is the 35%..70% 18%-grey band -> luma bin ~109!
    EXPECT_NEAR(static_cast<int>(peakLumaBin), expectedGrey8, 5);
    ws.scopes()->setPanelVisible(false);

    // 3. Generate 540p Proxy on the Full-Range S-Log3 file: Proxy MUST match Original in colour
    //    and MUST NOT be converted twice!
    ws.mediaBin()->generateProxy(QString::fromStdString(slogAssetId.value()));
    ASSERT_TRUE(pumpUntil([&] {
        const auto& a = ws.project()->project().assets.at(slogAssetId);
        return a.proxy.status == core::ProxyStatus::Ready;
    }));
    ws.playback()->setProxiesEnabled(true);
    ws.playback()->invalidateAssetFrames(slogAssetId);
    ws.playback()->requestFrameRefresh();
    ASSERT_TRUE(pumpUntil([&] {
        const auto d = ws.playback()->latestFrameDescriptor();
        return d != nullptr && !d->layers.empty() && d->layers[0].videoFrame != nullptr &&
               d->layers[0].videoFrame->height == 540U;
    }));
    const auto proxyPreviewImg = comp.renderToRgba8(*ws.playback()->latestFrameDescriptor());
    ASSERT_TRUE(proxyPreviewImg.hasValue());
    EXPECT_LT(meanAbsImageDiff(*origPreviewImg, *proxyPreviewImg), 4.0);

    const auto proxyMidGreyPx =
        proxyPreviewImg->pixelAt(proxyPreviewImg->width / 2U, proxyPreviewImg->height / 2U);
    EXPECT_NEAR(static_cast<int>(proxyMidGreyPx[0]), expectedGrey8, 4);

    // 4. Preview equals Export (even while proxy is enabled on the asset!)
    const fs::path exportedMov = tempRoot_ / "exported_log.mov";
    export_engine::ExportSettings expCfg;
    expCfg.outputPath = exportedMov;
    expCfg.container = export_engine::ExportContainer::Mov;
    expCfg.videoCodec = export_engine::VideoCodecPreference::ProRes;
    expCfg.includeAudio = false;
    expCfg.width = origPreviewImg->width;
    expCfg.height = origPreviewImg->height;
    expCfg.frameRate = core::kRate30;
    expCfg.exportRange = core::TimeRange{core::RationalTime{0, core::kRate30},
                                         core::RationalTime{10, core::kRate30}};
    const auto snapForExport = ws.project()->snapshotPublisher().acquire();
    ASSERT_NE(snapForExport, nullptr);
    const auto expRes = export_engine::ExportSession::run(*snapForExport, expCfg);
    ASSERT_TRUE(expRes.hasValue()) << expRes.error().message;

    {
        auto expDec = media::VideoDecoder::open(exportedMov);
        ASSERT_TRUE(expDec.hasValue()) << expDec.error().message;
        const auto expVf = expDec.value()->decodeFrameAt(core::RationalTime{6, core::kRate30});
        ASSERT_TRUE(expVf.hasValue()) << expVf.error().message;
        render::RenderFrameDescriptor expDesc;
        expDesc.targetWidth = origPreviewImg->width;
        expDesc.targetHeight = origPreviewImg->height;
        render::LayerRenderItem expLayer;
        expLayer.videoFrame = expVf.value(); // Exported MOV is already Rec.709 (no inputColor)
        expDesc.layers.push_back(expLayer);
        const auto expImg = comp.renderToRgba8(expDesc);
        ASSERT_TRUE(expImg.hasValue());
        EXPECT_LT(meanAbsImageDiff(*origPreviewImg, *expImg), 4.5);
    }

    // 5. Preview Render (`renderPreview`) converts once and invalidates when Input Color changes
    {
        export_engine::PreviewRenderStore store(
            tempRoot_ / "preview_renders", 256ULL * 1024ULL * 1024ULL);
        const core::FrameSpan span{0, 10};
        const std::string printBefore = core::spanFingerprint(*snapForExport, span);
        const auto prevMade = export_engine::renderPreview(
            *snapForExport, span, printBefore, store.fileFor(span, printBefore));
        ASSERT_TRUE(prevMade.hasValue()) << prevMade.error().message;
        store.add(prevMade.value());
        EXPECT_TRUE(store.has(span, printBefore));

        auto prevDec = media::VideoDecoder::open(prevMade->file);
        ASSERT_TRUE(prevDec.hasValue());
        const auto prevVf = prevDec.value()->decodeFrameAt(core::RationalTime{6, core::kRate30});
        ASSERT_TRUE(prevVf.hasValue());
        render::RenderFrameDescriptor prevDesc;
        prevDesc.targetWidth = origPreviewImg->width;
        prevDesc.targetHeight = origPreviewImg->height;
        render::LayerRenderItem prevLayer;
        prevLayer.videoFrame = prevVf.value();
        prevDesc.layers.push_back(prevLayer);
        const auto prevImg = comp.renderToRgba8(prevDesc);
        ASSERT_TRUE(prevImg.hasValue());
        EXPECT_LT(meanAbsImageDiff(*origPreviewImg, *prevImg), 5.0);

        // Verify selective FrameCache invalidation: cache 1 frame of `slogAssetId` (at `0.20s`)
        // and 1 frame of `rec709AssetId` (at `0.70s`) so `cachedFrameCount() == 2`. When we edit
        // `slogClipQId`'s Input Exposure while parked on `rec709Clip`, `slogAssetId`'s cached frame
        // is evicted (`2 -> 1`) while `rec709AssetId`'s cached frame stays intact!
        ws.playback()->seekSeconds(0.70);
        ASSERT_TRUE(pumpUntil([&] {
            const auto d = ws.playback()->latestFrameDescriptor();
            return d != nullptr && !d->layers.empty() && !d->layers[0].inputColor.has_value() &&
                   ws.playback()->cachedFrameCount() >= 2U;
        }));
        const std::size_t countBeforeEdit = ws.playback()->cachedFrameCount();
        ASSERT_GE(countBeforeEdit, 2U);

        ws.timeline()->selectClip(slogClipQId);
        ws.inspector()->setClipInputColorExposureEv(1.0);
        EXPECT_LT(ws.playback()->cachedFrameCount(), countBeforeEdit);
        EXPECT_GE(ws.playback()->cachedFrameCount(), 1U); // Unaffected `rec709AssetId` stays cached!

        ws.playback()->seekSeconds(0.20);
        ASSERT_TRUE(pumpUntil([&] {
            const auto d = ws.playback()->latestFrameDescriptor();
            return d != nullptr && !d->layers.empty() && d->layers[0].inputColor.has_value() &&
                   std::abs(d->layers[0].inputColor->exposureEv - 1.0f) < 1e-4f;
        }));
        const auto plusEvImg = comp.renderToRgba8(*ws.playback()->latestFrameDescriptor());
        ASSERT_TRUE(plusEvImg.hasValue());
        const auto plusGreyPx =
            plusEvImg->pixelAt(plusEvImg->width / 2U, plusEvImg->height / 2U);
        EXPECT_GT(static_cast<int>(plusGreyPx[0]), static_cast<int>(midGreyPx[0]) + 30);

        const auto snapAfterEv = ws.project()->snapshotPublisher().acquire();
        const std::string printAfter = core::spanFingerprint(*snapAfterEv, span);
        EXPECT_NE(printBefore, printAfter);
        EXPECT_FALSE(store.has(span, printAfter)); // Old preview render invalidated!

        // Undo brings back 0 EV and restores fingerprint
        ws.project()->undo();
        ASSERT_TRUE(pumpUntil([&] {
            const auto d = ws.playback()->latestFrameDescriptor();
            return d != nullptr && !d->layers.empty() && d->layers[0].inputColor.has_value() &&
                   std::abs(d->layers[0].inputColor->exposureEv) < 1e-4f;
        }));
        EXPECT_EQ(core::spanFingerprint(*ws.project()->snapshotPublisher().acquire(), span),
                  printBefore);
    }

    // 6. Match Color between S-Log3 clip and identical-scene Rec.709 clip produces near-identity grade
    ws.timeline()->selectClip(slogClipQId);
    ASSERT_TRUE(ws.colorMatch()->selectReferenceClip(refClipQId, 0.1));
    ASSERT_TRUE(pumpUntil([&] { return ws.colorMatch()->readyToApply(); }));
    ASSERT_TRUE(ws.colorMatch()->apply());
    const core::Clip* matchedClip = nullptr;
    for (const core::Track& t : ws.project()->activeSequence()->tracks) {
        for (const core::Clip& c : t.clips) {
            if (c.id == core::ClipId{slogClipQId.toStdString()}) {
                matchedClip = &c;
            }
        }
    }
    ASSERT_NE(matchedClip, nullptr);
    EXPECT_LT(std::abs(matchedClip->colorGrade.basic.exposure), 0.08f);
    EXPECT_NEAR(matchedClip->colorGrade.basic.contrast, 1.0f, 0.08f);
    ws.project()->undo(); // Undo Match Color

    // 7. Freeze Frame at playhead inherits log Input Color and converts once
    ws.playback()->setProxiesEnabled(false);
    ws.playback()->seekSeconds(0.20);
    ws.timeline()->selectClip(slogClipQId);
    ASSERT_TRUE(ws.timeline()->insertFreezeFrameAtPlayhead(1.0));
    ws.playback()->seekSeconds(0.25); // Inside the inserted freeze-frame hold clip
    ASSERT_TRUE(pumpUntil([&] {
        const auto d = ws.playback()->latestFrameDescriptor();
        return d != nullptr && !d->layers.empty() && d->layers[0].inputColor.has_value();
    }));
    const auto freezeImg = comp.renderToRgba8(*ws.playback()->latestFrameDescriptor());
    ASSERT_TRUE(freezeImg.hasValue());
    EXPECT_LT(meanAbsImageDiff(*origPreviewImg, *freezeImg), 2.0);

    // 8. Memory budget ceiling (< 1.5 GB for 8 GB profile)
    EXPECT_LT(core::readSystemMemory().ownBytes, 1536ULL * 1024ULL * 1024ULL);
    ws.shutdown();
}

} // namespace
} // namespace cutpro::app
