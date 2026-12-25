#include "app_workspace.h"

#include "../media/synthetic_media_builder.h"

#include <cutpro/core/serialization/template_serializer.h>
#include <cutpro/export/pipeline/export_session.h>
#include <cutpro/media/decode/video_decoder.h>

#include <QCoreApplication>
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
#include <string>
#include <thread>
#include <vector>

namespace cutpro::app {
namespace {

namespace fs = std::filesystem;

constexpr int kFullW = 640;
constexpr int kFullH = 360;
constexpr int kFrames = 24;

[[nodiscard]] bool pumpUntil(const std::function<bool()>& done, int timeoutMs = 120000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    return done();
}

[[nodiscard]] double objCenterX(std::size_t frame) noexcept {
    return 140.0 + 14.0 * static_cast<double>(frame);
}
constexpr double kObjCenterY = 180.0;
constexpr double kObjHalf = 26.0;

[[nodiscard]] std::uint8_t bgLuma(int x, int y) noexcept {
    const double v = 82.0 + 22.0 * std::sin(x * 0.04) + 18.0 * std::cos(y * 0.05);
    return static_cast<std::uint8_t>(std::clamp(v, 24.0, 140.0));
}

[[nodiscard]] double averageLumaInBox(const media::VideoFrame& frame,
                                      int x0,
                                      int y0,
                                      int x1,
                                      int y1) {
    const int cx0 = std::max(0, x0);
    const int cy0 = std::max(0, y0);
    const int cx1 = std::min(static_cast<int>(frame.width), x1);
    const int cy1 = std::min(static_cast<int>(frame.height), y1);
    double sum = 0.0;
    std::size_t n = 0;
    for (int y = cy0; y < cy1; ++y) {
        for (int x = cx0; x < cx1; ++x) {
            sum += frame.planeY[static_cast<std::size_t>(y) * frame.strideY + x];
            ++n;
        }
    }
    return n > 0 ? (sum / static_cast<double>(n)) : 0.0;
}

class ObjectRemovalAppTest : public ::testing::Test {
protected:
    void SetUp() override {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root_ = fs::temp_directory_path() / ("cutpro_obj_rem_app_" + std::to_string(stamp));
        fs::create_directories(root_ / "app");
        videoPath_ = root_ / "source_640x360.mkv";

        media::test::SyntheticVideoConfig cfg;
        cfg.width = kFullW;
        cfg.height = kFullH;
        cfg.timeBase = AVRational{1, 30};
        cfg.nominalFps = AVRational{30, 1};
        cfg.customLumaGenerator = [](std::size_t f, int w, int h, std::uint8_t* yPlane, int stride) {
            const double cx = objCenterX(f);
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    const bool inObj =
                        std::abs(x - cx) <= kObjHalf && std::abs(y - kObjCenterY) <= kObjHalf;
                    yPlane[y * stride + x] = inObj ? std::uint8_t{230} : bgLuma(x, y);
                }
            }
        };

        std::vector<media::test::SyntheticFrameSpec> specs;
        for (int i = 0; i < kFrames; ++i) {
            specs.push_back({i, 1, 128, 128, 128, false});
        }
        ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(videoPath_, cfg, specs));
        origFileSig_ = core::captureMediaFileSignature(videoPath_);

        workspace_ = std::make_unique<AppWorkspace>(root_ / "app");
        workspace_->mediaBin()->importFilePaths(
            {QString::fromStdU16String(videoPath_.u16string())});
        ASSERT_TRUE(pumpUntil([&] {
            return workspace_->mediaBin()->rowCount() == 1 &&
                   !workspace_->mediaBin()->busyImporting();
        }));

        const QString assetId =
            QString::fromStdString(workspace_->project()->project().assets.begin()->first.value());
        ASSERT_TRUE(workspace_->timeline()->addAssetToTimeline(assetId, QString(), 0.0));
        clipId_ = firstVideoClipId(*workspace_);
        ASSERT_FALSE(clipId_.isEmpty());
        workspace_->timeline()->selectClip(clipId_);
        workspace_->videoTools()->waitForCacheChecksForTesting();
        QCoreApplication::processEvents();
    }

    void TearDown() override {
        if (workspace_) {
            workspace_->shutdown();
            workspace_.reset();
        }
        QCoreApplication::processEvents();
        std::error_code ec;
        fs::remove_all(root_, ec);
    }

    [[nodiscard]] static QString firstVideoClipId(AppWorkspace& ws) {
        for (const core::Track& t : ws.project()->activeSequence()->tracks) {
            for (const core::Clip& c : t.clips) {
                if (std::holds_alternative<core::MediaClipSource>(c.source)) {
                    return QString::fromStdString(c.id.value());
                }
            }
        }
        return {};
    }

    [[nodiscard]] static QRectF boxForFrame(int frame) {
        return QRectF((objCenterX(static_cast<std::size_t>(frame)) - kObjHalf - 8.0) / kFullW,
                      (kObjCenterY - kObjHalf - 8.0) / kFullH,
                      (2.0 * kObjHalf + 16.0) / kFullW,
                      (2.0 * kObjHalf + 16.0) / kFullH);
    }

    fs::path root_;
    fs::path videoPath_;
    std::pair<std::uint64_t, std::int64_t> origFileSig_{0, 0};
    std::unique_ptr<AppWorkspace> workspace_;
    QString clipId_;
};

TEST_F(ObjectRemovalAppTest, BrushAndBoxCorrectionPreviewToggleUndoReloadRebuildTrimSpeedAndFullResExport) {
    VideoToolsController& tools = *workspace_->videoTools();
    PlaybackController& playback = *workspace_->playback();

    // 1. Brush mark + Undo
    playback.seekTime(core::RationalTime{0, core::kRate30});
    ASSERT_TRUE(tools.startMarkingObject(1));
    EXPECT_EQ(tools.marking(), 3);
    EXPECT_EQ(tools.objectMarkTool(), 1);
    ASSERT_TRUE(tools.objectStrokeBegin(0.20, 0.48));
    tools.objectStrokeMove(0.24, 0.52);
    ASSERT_TRUE(tools.objectStrokeEnd());
    EXPECT_TRUE(tools.hasObjectMarks());
    EXPECT_EQ(tools.objectMarkCount(), 1);
    EXPECT_GT(tools.canvasObjectStrokes(640.0, 360.0).size(), 0);

    workspace_->project()->undo();
    EXPECT_FALSE(tools.hasObjectMarks());

    // 2. Box mark on frame 0, follow across clip, and correct on frame 10
    ASSERT_TRUE(tools.startMarkingObject(0));
    ASSERT_TRUE(tools.setObjectBoxAtPlayhead(boxForFrame(0)));
    EXPECT_EQ(tools.objectMarkCount(), 1);
    EXPECT_TRUE(tools.atObjectMarkKeyframe());

    ASSERT_TRUE(tools.followObjectMarks());
    ASSERT_TRUE(pumpUntil([&] { return !tools.busy(); }));
    EXPECT_TRUE(tools.objectTracked());

    playback.seekTime(core::RationalTime{10, core::kRate30});
    ASSERT_TRUE(tools.startMarkingObject(0));
    ASSERT_TRUE(tools.setObjectBoxAtPlayhead(boxForFrame(10)));
    EXPECT_EQ(tools.objectMarkCount(), 2);
    EXPECT_TRUE(tools.hasPrevObjectMark());
    tools.seekPrevObjectMark();
    EXPECT_NEAR(playback.currentTime().toSecondsDouble(), 0.0, 0.02);
    EXPECT_TRUE(tools.hasNextObjectMark());
    tools.seekNextObjectMark();
    EXPECT_NEAR(playback.currentTime().toSecondsDouble(), 10.0 / 30.0, 0.02);

    // 3. Quick Preview for a short range before processing the whole clip
    ASSERT_TRUE(tools.previewObjectRemoval(0.5));
    ASSERT_TRUE(pumpUntil([&] { return !tools.busy(); }));
    tools.waitForCacheChecksForTesting();
    QCoreApplication::processEvents();
    EXPECT_TRUE(tools.objectRemovalOn());
    EXPECT_TRUE(tools.hasPreviewObjectCache());
    EXPECT_FALSE(tools.hasObjectCache());

    // 4. Full clip removal in pieces + toggle off/on + Undo/Redo
    tools.setObjectPieceFramesForTesting(6);
    ASSERT_TRUE(tools.startObjectRemoval());
    ASSERT_TRUE(pumpUntil([&] { return !tools.busy(); }));
    tools.waitForCacheChecksForTesting();
    QCoreApplication::processEvents();
    EXPECT_TRUE(tools.hasObjectCache());
    EXPECT_FALSE(tools.objectCacheMissing());

    tools.setObjectRemovalOn(false);
    EXPECT_FALSE(tools.objectRemovalOn());
    workspace_->project()->undo();
    EXPECT_TRUE(tools.objectRemovalOn());
    workspace_->project()->redo();
    EXPECT_FALSE(tools.objectRemovalOn());
    tools.setObjectRemovalOn(true);
    EXPECT_TRUE(tools.objectRemovalOn());

    // 5. Save `.cutpro` project, reopen in a fresh AppWorkspace, and confirm cache is found again!
    const fs::path projPath = root_ / "saved_project.cutpro";
    ASSERT_TRUE(workspace_->project()->saveProjectAsPath(
        QString::fromStdU16String(projPath.u16string())));

    workspace_->shutdown();
    workspace_.reset();
    QCoreApplication::processEvents();

    auto reopened = std::make_unique<AppWorkspace>(root_ / "app");
    ASSERT_TRUE(reopened->project()->openProjectPath(
        QString::fromStdU16String(projPath.u16string())));
    const QString reopenedClipId = firstVideoClipId(*reopened);
    ASSERT_FALSE(reopenedClipId.isEmpty());
    reopened->timeline()->selectClip(reopenedClipId);
    reopened->videoTools()->waitForCacheChecksForTesting();
    QCoreApplication::processEvents();

    EXPECT_TRUE(reopened->videoTools()->objectRemovalOn());
    EXPECT_TRUE(reopened->videoTools()->hasObjectCache());
    EXPECT_FALSE(reopened->videoTools()->objectCacheMissing());

    // 6. Export `.cptpl` template: local paths & per-file object marks/tracks are stripped
    core::TemplateManifest manifest;
    manifest.isTemplate = true;
    manifest.templateName = "No Local Paths";
    const auto pkgRes = core::exportProjectToTemplate(
        reopened->project()->project(), manifest, {core::ClipId{reopenedClipId.toStdString()}});
    ASSERT_TRUE(pkgRes.hasValue()) << pkgRes.error().message;
    const auto tplJson = core::serializeTemplateToJson(pkgRes.value());
    ASSERT_TRUE(tplJson.hasValue()) << tplJson.error().message;
    EXPECT_EQ(tplJson.value().find("cutpro_obj_rem_app"), std::string::npos);
    EXPECT_EQ(tplJson.value().find(".cpor"), std::string::npos);
    EXPECT_EQ(tplJson.value().find("objectRemoval"), std::string::npos);
    for (const auto& [aid, asset] : pkgRes.value().templateProject.assets) {
        EXPECT_TRUE(asset.filePath.empty()) << "Template asset leaked path: " << aid.value();
    }

    // 7. Evict/delete `.cpor` cache, trim clip & set 2.0x speed, then run full-res ExportSession!
    // Export must automatically rebuild at full 640x360 original resolution and remove the object!
    std::error_code rmEc;
    fs::remove_all(root_ / "app" / "cache" / "object_removal", rmEc);
    reopened->videoTools()->objectRemovalCache()->clearMemory();
    // Trigger refresh so cache probe observes missing `.cpor`
    reopened->videoTools()->setObjectEdgeBlend(0.36);
    reopened->project()->undo();
    reopened->videoTools()->waitForCacheChecksForTesting();
    QCoreApplication::processEvents();
    EXPECT_TRUE(reopened->videoTools()->objectCacheMissing());

    // Trim in-point by 3 frames and speed up to 2.0x
    ASSERT_TRUE(reopened->timeline()->trimClip(reopenedClipId, true, 3.0 / 30.0, false));
    ASSERT_TRUE(reopened->timeline()->setClipSpeed(reopenedClipId, 2.0));

    const auto exportSnap = reopened->project()->snapshotPublisher().acquire();
    ASSERT_NE(exportSnap, nullptr);

    const fs::path exportedMp4 = root_ / "exported_fullres.mp4";
    export_engine::ExportSettings expSettings;
    expSettings.outputPath = exportedMp4;
    expSettings.width = kFullW;
    expSettings.height = kFullH;
    expSettings.frameRate = core::kRate30;
    expSettings.container = export_engine::ExportContainer::Mp4;
    expSettings.videoCodec = export_engine::VideoCodecPreference::H264;
    expSettings.audioCodec = export_engine::AudioCodecPreference::None;
    expSettings.includeAudio = false;
    expSettings.videoBitrateBps = 6'000'000ULL;
    expSettings.appDataRoot = root_ / "app";

    const auto expRes = export_engine::ExportSession::run(*exportSnap, expSettings);
    ASSERT_TRUE(expRes.hasValue()) << expRes.error().message;
    EXPECT_TRUE(expRes->bypassedProxies);
    EXPECT_EQ(expRes->width, static_cast<std::uint32_t>(kFullW));
    EXPECT_EQ(expRes->height, static_cast<std::uint32_t>(kFullH));

    // Verify exported frame 0 (which maps to source frame 3 after trim!) has the bright 230-luma
    // unwanted object removed down to the dark ~82-luma background!
    media::VideoDecoderOptions decOpts;
    decOpts.hwMode = media::HwAccelMode::ForceSoftware;
    auto expDec = media::VideoDecoder::open(exportedMp4, decOpts);
    ASSERT_TRUE(expDec.hasValue());
    auto expFrame0 = expDec.value()->decodeFrameAt(core::RationalTime{0, core::kRate30});
    ASSERT_TRUE(expFrame0.hasValue());
    ASSERT_NE(expFrame0.value(), nullptr);
    EXPECT_EQ(expFrame0.value()->width, static_cast<std::uint32_t>(kFullW));
    EXPECT_EQ(expFrame0.value()->height, static_cast<std::uint32_t>(kFullH));

    const int ox0 = static_cast<int>(std::lround(objCenterX(3) - 16.0));
    const int oy0 = static_cast<int>(std::lround(kObjCenterY - 16.0));
    const int ox1 = static_cast<int>(std::lround(objCenterX(3) + 16.0));
    const int oy1 = static_cast<int>(std::lround(kObjCenterY + 16.0));
    const double exportedObjLuma = averageLumaInBox(*expFrame0.value(), ox0, oy0, ox1, oy1);
    EXPECT_LT(exportedObjLuma, 120.0)
        << "Expected 230-luma object at source frame 3 to be removed in full-res export (got "
        << exportedObjLuma << ")";

    // Original source video file must still be completely untouched!
    EXPECT_EQ(core::captureMediaFileSignature(videoPath_), origFileSig_);

    reopened->shutdown();
}

} // namespace
} // namespace cutpro::app
