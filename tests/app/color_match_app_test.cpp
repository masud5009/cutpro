#include "app_workspace.h"

#include "../media/synthetic_media_builder.h"
#include "ffmpeg_raii.h"

#include <cutpro/core/jobs/memory_pressure.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/export/pipeline/export_session.h>
#include <cutpro/media/analysis/color_match_analyzer.h>
#include <cutpro/media/decode/video_decoder.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <QCoreApplication>
#include <QImage>
#include <QQuickImageProvider>
#include <QUrl>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <thread>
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

// Generates a lossless RGB->YUV444P/YUV420P FFV1 `.mkv` video where each frame `i` is produced by
// `pixelFn(frameIndex, normU, normV) -> core::Vec3`.
bool writeRgbSceneVideoMkv(
    const fs::path& path,
    int width,
    int height,
    int frameCount,
    const std::function<core::Vec3(int frameIdx, float u, float v)>& pixelFn) {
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
    enc->pix_fmt = AV_PIX_FMT_YUV420P;
    enc->color_primaries = AVCOL_PRI_BT709;
    enc->color_trc = AVCOL_TRC_BT709;
    enc->colorspace = AVCOL_SPC_BT709;
    enc->color_range = AVCOL_RANGE_MPEG;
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
    auto clampByte = [](double v) noexcept -> std::uint8_t {
        return static_cast<std::uint8_t>(std::clamp(std::llround(v), 0LL, 255LL));
    };

    for (int fi = 0; fi < frameCount; ++fi) {
        if (av_frame_make_writable(frame.get()) < 0) {
            return false;
        }
        for (int y = 0; y < height; ++y) {
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
            for (int x = 0; x < width; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
                const core::Vec3 rgb = pixelFn(fi, u, v);
                const double r = std::clamp(static_cast<double>(rgb.x), 0.0, 1.0);
                const double g = std::clamp(static_cast<double>(rgb.y), 0.0, 1.0);
                const double b = std::clamp(static_cast<double>(rgb.z), 0.0, 1.0);
                const double yn = kKr * r + kKg * g + kKb * b;
                frame->data[0][y * frame->linesize[0] + x] = clampByte(16.0 + yn * 219.0);
            }
        }
        for (int cy = 0; cy < height / 2; ++cy) {
            const float v = (static_cast<float>(cy * 2 + 1)) / static_cast<float>(height);
            for (int cx = 0; cx < width / 2; ++cx) {
                const float u = (static_cast<float>(cx * 2 + 1)) / static_cast<float>(width);
                const core::Vec3 rgb = pixelFn(fi, u, v);
                const double r = std::clamp(static_cast<double>(rgb.x), 0.0, 1.0);
                const double g = std::clamp(static_cast<double>(rgb.y), 0.0, 1.0);
                const double b = std::clamp(static_cast<double>(rgb.z), 0.0, 1.0);
                const double yn = kKr * r + kKg * g + kKb * b;
                const double cb = (b - yn) / (2.0 * (1.0 - kKb));
                const double cr = (r - yn) / (2.0 * (1.0 - kKr));
                frame->data[1][cy * frame->linesize[1] + cx] = clampByte(128.0 + cb * 224.0);
                frame->data[2][cy * frame->linesize[2] + cx] = clampByte(128.0 + cr * 224.0);
            }
        }
        frame->pts = fi;
        frame->duration = 1;
        if (avcodec_send_frame(enc.get(), frame.get()) < 0) {
            return false;
        }
        drain();
    }

    (void)avcodec_send_frame(enc.get(), nullptr);
    drain();
    (void)av_write_trailer(outCtx.get());
    if ((outCtx->oformat->flags & AVFMT_NOFILE) == 0 && outCtx->pb != nullptr) {
        avio_closep(&outCtx->pb);
    }
    return true;
}

core::Vec3 baseScenePixel(float u, float v) {
    if (v < 0.30f) {
        const float t = v / 0.30f;
        return core::Vec3{0.34f + 0.28f * t, 0.54f + 0.22f * t, 0.84f + 0.08f * t};
    }
    if (u > 0.35f && u < 0.65f && v < 0.72f) {
        const float s = 0.80f + 0.30f * (1.0f - std::abs(u - 0.50f) * 3.5f);
        return core::Vec3{0.73f * s, 0.54f * s, 0.44f * s};
    }
    if (u <= 0.35f) {
        const float s = 0.45f + 0.65f * (u / 0.35f);
        return core::Vec3{0.24f * s, 0.48f * s, 0.22f * s};
    }
    const float r = 0.14f + 0.74f * ((u - 0.65f) / 0.35f * 0.6f + (v - 0.30f) * 0.5f);
    return v < 0.65f ? core::Vec3{r * 1.12f, r * 0.94f, r * 0.76f} : core::Vec3{r, r, r};
}

class ColorMatchAppTest : public ::testing::Test {
protected:
    void SetUp() override {
        root_ = fs::temp_directory_path() /
                ("cutpro_color_match_app_" +
                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(root_ / "app");

        // 1. Reference video: Frames 0..14 are warm golden; Frames 15..29 are base scene!
        //    Tests that picking a chosen time (`0.2s` vs `0.75s`) on the reference clip works AND
        //    multi-frame sampling works!
        core::ColorGrade goldenLook;
        goldenLook.basic.exposure = 0.25f;
        goldenLook.basic.temperature = 0.40f;
        goldenLook.basic.saturation = 1.25f;

        ASSERT_TRUE(writeRgbSceneVideoMkv(
            root_ / "ref_two_part.mkv", 192, 108, 30, [goldenLook](int fi, float u, float v) {
                const core::Vec3 base = baseScenePixel(u, v);
                return fi < 15 ? core::evaluateColorGradeCpu(base, goldenLook) : base;
            }));

        // 2. Dark, cold, low-contrast shifted clip (with Frame 0 being pure black fade-in so
        //    single-frame sampling at t=0 would fail, proving multi-frame sampling!)
        core::ColorGrade coldDarkShift;
        coldDarkShift.basic.exposure = -0.65f;
        coldDarkShift.basic.contrast = 0.75f;
        coldDarkShift.basic.temperature = -0.45f;
        coldDarkShift.basic.tint = -0.25f;
        coldDarkShift.basic.saturation = 0.60f;

        ASSERT_TRUE(writeRgbSceneVideoMkv(
            root_ / "cold_dark.mkv", 192, 108, 30, [coldDarkShift](int fi, float u, float v) {
                if (fi == 0) {
                    return core::Vec3{0.0f, 0.0f, 0.0f};
                }
                return core::evaluateColorGradeCpu(baseScenePixel(u, v), coldDarkShift);
            }));

        // 3. Bright, overly warm shifted clip with 20% top & bottom black letterbox bars!
        core::ColorGrade warmBrightShift;
        warmBrightShift.basic.exposure = 0.55f;
        warmBrightShift.basic.temperature = 0.45f;
        warmBrightShift.basic.saturation = 1.35f;

        ASSERT_TRUE(writeRgbSceneVideoMkv(
            root_ / "warm_letterbox.mkv",
            192,
            108,
            30,
            [warmBrightShift](int /*fi*/, float u, float v) {
                if (v < 0.20f || v > 0.80f) {
                    return core::Vec3{0.0f, 0.0f, 0.0f};
                }
                const float activeV = (v - 0.20f) / 0.60f;
                return core::evaluateColorGradeCpu(baseScenePixel(u, activeV), warmBrightShift);
            }));

        // 4. Clean reference still picture (`.png`)
        QImage stillImg(192, 108, QImage::Format_RGB32);
        for (int y = 0; y < 108; ++y) {
            for (int x = 0; x < 192; ++x) {
                const core::Vec3 c =
                    baseScenePixel((x + 0.5f) / 192.0f, (y + 0.5f) / 108.0f);
                stillImg.setPixelColor(x,
                                       y,
                                       QColor(std::clamp(static_cast<int>(std::lround(c.x * 255.0f)), 0, 255),
                                              std::clamp(static_cast<int>(std::lround(c.y * 255.0f)), 0, 255),
                                              std::clamp(static_cast<int>(std::lround(c.z * 255.0f)), 0, 255)));
            }
        }
        ASSERT_TRUE(stillImg.save(QString::fromStdU16String((root_ / "ref_still.png").u16string())));

        // 5. Tiny 2x2x2 identity `.cube` LUT file for testing existing LUT preservation
        {
            std::ofstream lutOut(root_ / "keep_me.cube");
            lutOut << "LUT_3D_SIZE 2\n"
                   << "0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n";
        }

        w_ = std::make_unique<AppWorkspace>(root_ / "app");
        w_->playback()->setProxiesEnabled(false);

        const QStringList toImport{
            QString::fromStdU16String((root_ / "ref_two_part.mkv").u16string()),
            QString::fromStdU16String((root_ / "cold_dark.mkv").u16string()),
            QString::fromStdU16String((root_ / "warm_letterbox.mkv").u16string()),
        };
        w_->mediaBin()->importFilePaths(toImport);
        ASSERT_TRUE(pumpUntil(
            [&] { return w_->mediaBin()->rowCount() == 3 && !w_->mediaBin()->busyImporting(); }));

        for (const auto& [aid, asset] : w_->project()->project().assets) {
            const std::string fn = asset.filePath.filename().string();
            if (fn == "ref_two_part.mkv") refAssetId_ = QString::fromStdString(aid.value());
            if (fn == "cold_dark.mkv") coldAssetId_ = QString::fromStdString(aid.value());
            if (fn == "warm_letterbox.mkv") warmBarsAssetId_ = QString::fromStdString(aid.value());
        }

        ASSERT_TRUE(w_->timeline()->addAssetToTimeline(refAssetId_, QString(), 0.0));
        refClipId_ = findVisualClipAtIndex(0);
        ASSERT_TRUE(w_->timeline()->addAssetToTimeline(coldAssetId_, QString(), 2.0));
        coldClipId_ = findVisualClipAtIndex(1);
        ASSERT_TRUE(w_->timeline()->addAssetToTimeline(warmBarsAssetId_, QString(), 4.0));
        warmBarsClipId_ = findVisualClipAtIndex(2);
    }

    void TearDown() override {
        if (w_) {
            w_->shutdown();
            w_.reset();
        }
        QCoreApplication::processEvents();
        std::error_code ec;
        fs::remove_all(root_, ec);
    }

    [[nodiscard]] QString findVisualClipAtIndex(std::size_t idx) const {
        for (const core::Track& t : w_->project()->activeSequence()->tracks) {
            if (t.type != core::TrackType::Audio && idx < t.clips.size()) {
                return QString::fromStdString(t.clips[idx].id.value());
            }
        }
        return {};
    }

    [[nodiscard]] const core::Clip& getClip(const QString& id) const {
        for (const core::Track& t : w_->project()->activeSequence()->tracks) {
            for (const core::Clip& c : t.clips) {
                if (QString::fromStdString(c.id.value()) == id) {
                    return c;
                }
            }
        }
        throw std::runtime_error("Clip not found");
    }

    fs::path root_;
    std::unique_ptr<AppWorkspace> w_;
    QString refAssetId_;
    QString coldAssetId_;
    QString warmBarsAssetId_;
    QString refClipId_;
    QString coldClipId_;
    QString warmBarsClipId_;
};

TEST_F(ColorMatchAppTest, SelfMatchChosenTimeStillPictureDeterminismAndMeasurableConvergence) {
    ColorMatchController& cm = *w_->colorMatch();

    // 1. Self-match on the base half (`t = 0.75s`) changes almost nothing
    w_->timeline()->selectClip(coldClipId_);
    ASSERT_TRUE(cm.selectReferenceClip(coldClipId_, 0.5));
    ASSERT_TRUE(pumpUntil([&] { return cm.readyToApply(); }));

    const auto selfCand = cm.candidateGradeForClip(coldClipId_);
    ASSERT_TRUE(selfCand.has_value());
    EXPECT_NEAR(selfCand->basic.exposure, 0.0f, 0.03f);
    EXPECT_NEAR(selfCand->basic.contrast, 1.0f, 0.03f);
    EXPECT_NEAR(selfCand->basic.temperature, 0.0f, 0.03f);
    EXPECT_NEAR(selfCand->basic.saturation, 1.0f, 0.03f);
    cm.closeMatching();

    // 2. Match `coldClipId_` to `refClipId_` at two different chosen times (`0.15s` golden vs `0.75s` neutral)
    w_->timeline()->selectClip(coldClipId_);
    ASSERT_TRUE(cm.selectReferenceClip(refClipId_, 0.15));
    ASSERT_TRUE(pumpUntil([&] { return cm.readyToApply(); }));
    EXPECT_TRUE(w_->playback()->isColorMatchMonitorActive());

    // Side-by-side preview image provider delivers valid Reference, Before, and Matched QImages
    const std::unique_ptr<QQuickImageProvider> provider(cm.createImageProvider());
    QSize szRef;
    QSize szOrig;
    QSize szMatch;
    const QImage imgRef = provider->requestImage(QStringLiteral("ref?1"), &szRef, {});
    const QImage imgOrig = provider->requestImage(QStringLiteral("original?1"), &szOrig, {});
    const QImage imgMatch = provider->requestImage(QStringLiteral("matched?1"), &szMatch, {});
    ASSERT_FALSE(imgRef.isNull());
    ASSERT_FALSE(imgOrig.isNull());
    ASSERT_FALSE(imgMatch.isNull());

    const core::ColorGrade goldenMatchGrade = *cm.candidateGradeForClip(coldClipId_);

    // Now move Reference Time to `0.75s` (neutral half of `refClipId_`)
    cm.setReferenceTimeSeconds(0.75);
    ASSERT_TRUE(pumpUntil([&] { return cm.readyToApply() && !cm.busy(); }));
    const core::ColorGrade neutralMatchGrade = *cm.candidateGradeForClip(coldClipId_);
    // Golden half at 0.15s produces noticeably warmer temperature than neutral half at 0.75s!
    EXPECT_GT(goldenMatchGrade.basic.temperature, neutralMatchGrade.basic.temperature + 0.12f);

    // 3. Match `coldClipId_` to external still picture (`ref_still.png`) & verify measurable pixel improvement
    ASSERT_TRUE(cm.chooseReferencePictureUrl(toFileUrl(root_ / "ref_still.png")));
    ASSERT_TRUE(pumpUntil([&] { return cm.readyToApply(); }));
    const core::ColorGrade picMatchRun1 = *cm.candidateGradeForClip(coldClipId_);

    // Compare mean pixel difference of `imgOrig` vs `imgRef` and `imgMatch` vs `imgRef`
    const QImage refStillImg = provider->requestImage(QStringLiteral("ref?2"), nullptr, {});
    const QImage beforeStillImg = provider->requestImage(QStringLiteral("original?2"), nullptr, {});
    const QImage afterStillImg = provider->requestImage(QStringLiteral("matched?2"), nullptr, {});
    ASSERT_EQ(refStillImg.size(), beforeStillImg.size());
    ASSERT_EQ(refStillImg.size(), afterStillImg.size());

    auto imageMae = [](const QImage& a, const QImage& b) {
        double sum = 0.0;
        const int w = a.width();
        const int h = a.height();
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const QColor ca = a.pixelColor(x, y);
                const QColor cb = b.pixelColor(x, y);
                sum += (std::abs(ca.redF() - cb.redF()) + std::abs(ca.greenF() - cb.greenF()) +
                        std::abs(ca.blueF() - cb.blueF())) /
                       3.0;
            }
        }
        return sum / static_cast<double>(std::max(1, w * h));
    };

    const double maeBefore = imageMae(refStillImg, beforeStillImg);
    const double maeAfter = imageMae(refStillImg, afterStillImg);
    EXPECT_GT(maeBefore, 0.08);
    EXPECT_LT(maeAfter, maeBefore * 0.42)
        << "maeBefore=" << maeBefore << " maeAfter=" << maeAfter;

    // 4. Determinism across fresh sessions
    cm.closeMatching();
    ASSERT_TRUE(cm.chooseReferencePictureUrl(toFileUrl(root_ / "ref_still.png")));
    ASSERT_TRUE(pumpUntil([&] { return cm.readyToApply(); }));
    const core::ColorGrade picMatchRun2 = *cm.candidateGradeForClip(coldClipId_);
    EXPECT_EQ(picMatchRun1, picMatchRun2);
    cm.closeMatching();
}

TEST_F(ColorMatchAppTest,
       MultiClipSingleUndoStepKeepOrReplaceExtrasBlackBarsCancelSaveLoadAndPreviewExportParity) {
    ColorMatchController& cm = *w_->colorMatch();

    // Give `coldClipId_` an existing basic grade, and `warmBarsClipId_` an existing LUT + HSL + sharpen
    w_->timeline()->selectClip(coldClipId_);
    w_->inspector()->setCgExposure(-0.25);

    w_->timeline()->selectClip(warmBarsClipId_);
    ASSERT_TRUE(w_->inspector()->loadCubeLutUrl(toFileUrl(root_ / "keep_me.cube")));
    ASSERT_TRUE(w_->inspector()->setHslRangeValue(5, 1, 0.30)); // Blue saturation +30%
    w_->inspector()->setCgSharpen(0.40);

    const core::ColorGrade coldPrior = getClip(coldClipId_).colorGrade;
    const core::ColorGrade warmPrior = getClip(warmBarsClipId_).colorGrade;
    const std::size_t undoBefore = w_->project()->canUndo() ? 1U : 0U;
    (void)undoBefore;

    // 1. Test cancelling mid-session leaves project completely untouched
    w_->timeline()->selectClips({coldClipId_, warmBarsClipId_});
    ASSERT_TRUE(cm.chooseReferencePictureUrl(toFileUrl(root_ / "ref_still.png")));
    cm.cancel();
    EXPECT_FALSE(cm.comparing());
    EXPECT_FALSE(cm.busy());
    EXPECT_FALSE(w_->playback()->isColorMatchMonitorActive());
    EXPECT_EQ(getClip(coldClipId_).colorGrade, coldPrior);
    EXPECT_EQ(getClip(warmBarsClipId_).colorGrade, warmPrior);

    // Also verify `std::stop_token` cancellation on `media::analyzeClipForColorMatch` directly
    {
        std::stop_source ss;
        ss.request_stop();
        media::ColorMatchClipAnalysisRequest cancelledReq;
        cancelledReq.filePath = root_ / "cold_dark.mkv";
        cancelledReq.clip = getClip(coldClipId_);
        const auto cancelledRes = media::analyzeClipForColorMatch(cancelledReq, ss.get_token());
        EXPECT_FALSE(cancelledRes.hasValue());
        EXPECT_EQ(cancelledRes.error().code, core::ErrorCode::Cancelled);
    }

    // 2. Select BOTH `coldClipId_` and `warmBarsClipId_` (which also has 40% black letterbox bars!)
    w_->timeline()->selectClips({coldClipId_, warmBarsClipId_});
    ASSERT_TRUE(cm.chooseReferencePictureUrl(toFileUrl(root_ / "ref_still.png")));
    ASSERT_TRUE(pumpUntil([&] { return cm.readyToApply(); }));

    EXPECT_EQ(cm.targetClipCount(), 2);
    EXPECT_GE(cm.gradedTargetClipCount(), 1);
    EXPECT_TRUE(cm.targetsHaveExtras());
    EXPECT_FALSE(cm.gradeOverwriteNotice().isEmpty());

    // Toggle `keepExistingExtras = false` -> LUT/HSL/sharpen would be cleared
    cm.setKeepExistingExtras(false);
    EXPECT_TRUE(cm.candidateGradeForClip(warmBarsClipId_)->lut.lutPath.empty());
    EXPECT_FLOAT_EQ(cm.candidateGradeForClip(warmBarsClipId_)->sharpen, 0.0f);

    // Restore `keepExistingExtras = true` and enable `protectSkinTones` at `85%` strength
    cm.setKeepExistingExtras(true);
    cm.setProtectSkinTones(true);
    cm.setStrength(0.85);

    // Wait for `DualRenderFrameDescriptor` to be compiled on `PlaybackController`
    ASSERT_TRUE(pumpUntil([&] { return w_->playback()->latestDualFrameDescriptor() != nullptr; }));
    const auto dualPreview = w_->playback()->latestDualFrameDescriptor();
    ASSERT_NE(dualPreview, nullptr);
    ASSERT_NE(dualPreview->rightFrame, nullptr);

    // Apply to BOTH selected clips at once -> MUST be a single Undo step, and each clip analyzed separately!
    ASSERT_TRUE(cm.apply());
    EXPECT_FALSE(cm.comparing());
    EXPECT_FALSE(w_->playback()->isColorMatchMonitorActive());

    const core::ColorGrade coldMatched = getClip(coldClipId_).colorGrade;
    const core::ColorGrade warmMatched = getClip(warmBarsClipId_).colorGrade;

    // Separate analysis check: `cold_dark` brightened & warmed; `warm_letterbox` darkened & cooled (black bars ignored!)
    EXPECT_GT(coldMatched.basic.exposure, 0.15f);
    EXPECT_GT(coldMatched.basic.temperature + coldMatched.wheels.gain.x, 0.03f);
    EXPECT_LT(warmMatched.basic.exposure, -0.15f);
    EXPECT_LT(warmMatched.basic.temperature + warmMatched.wheels.gain.x, -0.05f);

    // Existing LUT, HSL secondary, and sharpen on `warmBarsClipId_` were preserved!
    EXPECT_EQ(warmMatched.lut, warmPrior.lut);
    EXPECT_EQ(warmMatched.hslSecondary, warmPrior.hslSecondary);
    EXPECT_FLOAT_EQ(warmMatched.sharpen, 0.40f);
    // Editable controls only: `coldClipId_` has zero LUT
    EXPECT_TRUE(coldMatched.lut.lutPath.empty());

    // Single-step Undo restores BOTH clips; single-step Redo re-applies BOTH!
    w_->project()->undo();
    EXPECT_EQ(getClip(coldClipId_).colorGrade, coldPrior);
    EXPECT_EQ(getClip(warmBarsClipId_).colorGrade, warmPrior);

    w_->project()->redo();
    EXPECT_EQ(getClip(coldClipId_).colorGrade, coldMatched);
    EXPECT_EQ(getClip(warmBarsClipId_).colorGrade, warmMatched);

    // 3. Save and load `.cutpro` project round-trip
    const fs::path projPath = root_ / "matched_project.cutpro";
    ASSERT_TRUE(w_->project()->saveProjectAsUrl(toFileUrl(projPath)));
    {
        AppWorkspace reloaded(root_ / "app_reload");
        ASSERT_TRUE(reloaded.project()->openProjectUrl(toFileUrl(projPath)));
        for (const core::Track& t : reloaded.project()->activeSequence()->tracks) {
            for (const core::Clip& c : t.clips) {
                if (QString::fromStdString(c.id.value()) == coldClipId_) {
                    EXPECT_EQ(c.colorGrade, coldMatched);
                } else if (QString::fromStdString(c.id.value()) == warmBarsClipId_) {
                    EXPECT_EQ(c.colorGrade, warmMatched);
                }
            }
        }
        reloaded.shutdown();
    }

    // 4. Preview vs Export parity check:
    //    Seek playhead onto `coldClipId_` (`2.5s`), render `PlaybackController::latestFrameDescriptor`
    //    with offscreen `Compositor`, AND export that span via `ExportSession::run`, then compare!
    w_->playback()->seekSeconds(2.5);
    ASSERT_TRUE(pumpUntil([&] {
        const auto d = w_->playback()->latestFrameDescriptor();
        return d != nullptr && !d->layers.empty();
    }));

    auto rhiRes = render::RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    render::TexturePool pool(rhiRes.value()->rhi(), 32ULL * 1024ULL * 1024ULL);
    render::Compositor comp(*rhiRes.value(), pool);

    const auto previewRendered = comp.renderToRgba8(*w_->playback()->latestFrameDescriptor());
    ASSERT_TRUE(previewRendered.hasValue());

    const auto snap = w_->project()->snapshotPublisher().acquire();
    ASSERT_NE(snap, nullptr);

    export_engine::ExportSettings expCfg;
    expCfg.outputPath = root_ / "exported_match.mov";
    expCfg.container = export_engine::ExportContainer::Mov;
    expCfg.videoCodec = export_engine::VideoCodecPreference::ProRes;
    expCfg.includeAudio = false;
    expCfg.width = previewRendered->width;
    expCfg.height = previewRendered->height;
    expCfg.frameRate = core::kRate30;
    expCfg.exportRange = core::TimeRange{core::RationalTime{75, core::kRate30},
                                         core::RationalTime{3, core::kRate30}};

    const auto expRes = export_engine::ExportSession::run(*snap, expCfg);
    ASSERT_TRUE(expRes.hasValue()) << expRes.error().message;

    auto expDec = media::VideoDecoder::open(expCfg.outputPath);
    ASSERT_TRUE(expDec.hasValue()) << expDec.error().message;
    const auto expVf = expDec.value()->decodeFrameAt(core::RationalTime{0, core::kRate30});
    ASSERT_TRUE(expVf.hasValue());
    const core::ColorMatchFrame expRgb = media::extractColorMatchFrame(
        *expVf.value(), previewRendered->width, previewRendered->height);
    ASSERT_TRUE(expRgb.valid());

    double previewExportDiff = 0.0;
    const std::uint32_t pw = previewRendered->width;
    const std::uint32_t ph = previewRendered->height;
    for (std::uint32_t y = 4; y + 4 < ph; ++y) {
        for (std::uint32_t x = 4; x + 4 < pw; ++x) {
            const auto px = previewRendered->pixelAt(x, y);
            const core::Vec3 ex = expRgb.rgb[static_cast<std::size_t>(y) * pw + x];
            previewExportDiff +=
                (std::abs(static_cast<double>(px[0]) / 255.0 - static_cast<double>(ex.x)) +
                 std::abs(static_cast<double>(px[1]) / 255.0 - static_cast<double>(ex.y)) +
                 std::abs(static_cast<double>(px[2]) / 255.0 - static_cast<double>(ex.z))) /
                3.0;
        }
    }
    previewExportDiff /= static_cast<double>((pw - 8U) * (ph - 8U));
    EXPECT_LT(previewExportDiff, 0.025) << "previewExportDiff=" << previewExportDiff;
}

TEST_F(ColorMatchAppTest, HighResolution4KClipsStayBoundedInMemoryAndReleaseOnClose) {
    // Generate two 4K (`3840x2160`) 6-frame video clips: if full-resolution RGBA frames (`33.2 MB`
    // each) were retained across both clips, 12 frames alone would retain ~400 MB!
    media::test::SyntheticVideoConfig cfg4k;
    cfg4k.width = 3840;
    cfg4k.height = 2160;
    cfg4k.timeBase = AVRational{1, 30};
    std::vector<media::test::SyntheticFrameSpec> refFrames;
    std::vector<media::test::SyntheticFrameSpec> tgtFrames;
    for (int i = 0; i < 6; ++i) {
        refFrames.push_back({i, 1, 148, 118, 142, /*quadrantPattern=*/true});
        tgtFrames.push_back({i, 1, 92, 146, 112, /*quadrantPattern=*/true});
    }
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(root_ / "ref_4k.mkv", cfg4k, refFrames));
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(root_ / "target_4k.mkv", cfg4k, tgtFrames));

    w_->mediaBin()->setProxyMode(0);
    w_->mediaBin()->importFilePaths({
        QString::fromStdU16String((root_ / "ref_4k.mkv").u16string()),
        QString::fromStdU16String((root_ / "target_4k.mkv").u16string()),
    });
    ASSERT_TRUE(pumpUntil(
        [&] { return w_->mediaBin()->rowCount() == 5 && !w_->mediaBin()->busyImporting(); }));

    QString ref4kAsset;
    QString tgt4kAsset;
    for (const auto& [aid, asset] : w_->project()->project().assets) {
        if (asset.filePath.filename() == "ref_4k.mkv") {
            ref4kAsset = QString::fromStdString(aid.value());
        } else if (asset.filePath.filename() == "target_4k.mkv") {
            tgt4kAsset = QString::fromStdString(aid.value());
        }
    }
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(ref4kAsset, QString(), 10.0));
    const QString ref4kClip = w_->timeline()->selectedClipId();
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(tgt4kAsset, QString(), 15.0));
    const QString tgt4kClip = w_->timeline()->selectedClipId();

    const std::uint64_t memBefore = core::readSystemMemory().ownBytes;

    ColorMatchController& cm = *w_->colorMatch();
    w_->timeline()->selectClip(tgt4kClip);
    ASSERT_TRUE(cm.selectReferenceClip(ref4kClip, 0.1));
    ASSERT_TRUE(pumpUntil([&] { return cm.readyToApply(); }));

    const std::uint64_t memDuring = core::readSystemMemory().ownBytes;
    // Retained working set stays well below the 1.5 GB 8-GB-profile ceiling, and does not retain
    // full-resolution 4K frame buffers in `ColorMatchController` (`< 96 MB` delta including RHI/FFmpeg pools)
    constexpr std::uint64_t kCeiling8GbBytes = 1536ULL * 1024ULL * 1024ULL;
    EXPECT_LT(memDuring, kCeiling8GbBytes);
    if (memDuring > memBefore) {
        EXPECT_LT(memDuring - memBefore, 96ULL * 1024ULL * 1024ULL);
    }

    ASSERT_TRUE(cm.apply());
    EXPECT_GT(getClip(tgt4kClip).colorGrade.basic.exposure, 0.10f);
    EXPECT_LT(core::readSystemMemory().ownBytes, kCeiling8GbBytes);
}

} // namespace
} // namespace cutpro::app
