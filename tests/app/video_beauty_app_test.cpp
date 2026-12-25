#include "app_workspace.h"

#include "../media/synthetic_media_builder.h"

#include <cutpro/core/serialization/template_serializer.h>

#include <QCoreApplication>

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::app {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] bool pumpUntil(const std::function<bool()>& done, int timeoutMs = 60000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    return done();
}

class FakeTwoFaceFinder final : public ai::IFaceFinder {
public:
    core::Result<std::vector<ai::PictureRect>> find(const ai::Picture& p) override {
        const int w = static_cast<int>(p.width);
        const int h = static_cast<int>(p.height);
        return std::vector<ai::PictureRect>{
            ai::PictureRect{w / 6, h / 4, w / 8, h / 3},
            ai::PictureRect{w * 2 / 3, h / 4, w / 8, h / 3},
        };
    }
};

class VideoBeautyAppTest : public ::testing::Test {
protected:
    void SetUp() override {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root_ = fs::temp_directory_path() / ("cutpro_beauty_app_" + std::to_string(stamp));
        fs::create_directories(root_ / "app");
        videoPath_ = root_ / "people.mkv";

        media::test::SyntheticVideoConfig cfg;
        cfg.width = 320;
        cfg.height = 180;
        cfg.timeBase = AVRational{1, 30};
        cfg.nominalFps = AVRational{30, 1};
        cfg.customLumaGenerator = [](std::size_t, int w, int h, std::uint8_t* yPlane, int stride) {
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    yPlane[y * stride + x] = static_cast<std::uint8_t>(
                        80 + 40 * std::sin(x * 0.04) + 30 * std::cos(y * 0.05));
                }
            }
        };
        std::vector<media::test::SyntheticFrameSpec> specs;
        for (int i = 0; i < 30; ++i) {
            specs.push_back({i, 1, 128, 128, 128, false});
        }
        ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(videoPath_, cfg, specs));

        workspace_ = std::make_unique<AppWorkspace>(root_ / "app");
        workspace_->videoTools()->setFaceFinderForTesting([] {
            return std::make_unique<FakeTwoFaceFinder>();
        });
        workspace_->mediaBin()->importFilePaths({QString::fromStdU16String(videoPath_.u16string())});
        ASSERT_TRUE(pumpUntil([&] {
            return workspace_->mediaBin()->rowCount() == 1 && !workspace_->mediaBin()->busyImporting();
        }));
        const QString assetId =
            QString::fromStdString(workspace_->project()->project().assets.begin()->first.value());
        ASSERT_TRUE(workspace_->timeline()->addAssetToTimeline(assetId, QString(), 0.0));
        const auto& seq = workspace_->project()->project().sequences.at(workspace_->project()->activeSequenceId());
        for (const auto& t : seq.tracks) {
            if (t.type == core::TrackType::Video && !t.clips.empty()) {
                clipId_ = QString::fromStdString(t.clips.front().id.value());
                break;
            }
        }
        ASSERT_FALSE(clipId_.isEmpty());
        workspace_->timeline()->selectClip(clipId_);
    }

    void TearDown() override {
        workspace_.reset();
        std::error_code ec;
        fs::remove_all(root_, ec);
    }

    fs::path root_;
    fs::path videoPath_;
    std::unique_ptr<AppWorkspace> workspace_;
    QString clipId_;
};

TEST_F(VideoBeautyAppTest, AnalyzeSelectFacePresetUndoSaveReopenAndTemplate) {
    VideoToolsController* tools = workspace_->videoTools();
    ASSERT_TRUE(tools->isVideo());

    // Analyze two faces on background worker
    ASSERT_TRUE(tools->analyzeFacesForBeauty());
    ASSERT_TRUE(pumpUntil([&] { return !tools->busy(); }, 60000));
    EXPECT_FALSE(tools->statusIsError()) << tools->statusText().toStdString();
    EXPECT_TRUE(tools->beautyHasTracks());
    ASSERT_EQ(tools->beautyFaceOptions().size(), 3); // All Faces + Face 1 + Face 2

    // Pick second face, adjust sliders, apply makeup preset, toggle before/after
    tools->setBeautyTargetFaceId(1);
    EXPECT_EQ(tools->beautyTargetFaceId(), 1);
    tools->beginAdjust();
    tools->setFaceSmooth(0.60);
    tools->setFaceDarkCircles(0.35);
    tools->setFaceNoseSize(-0.20);
    ASSERT_TRUE(tools->applyMakeupPreset(QStringLiteral("everyday")));
    EXPECT_EQ(tools->makeupPresetId(), QStringLiteral("everyday"));
    tools->setBeautyEnabled(false);
    EXPECT_FALSE(tools->beautyEnabled());
    tools->setBeautyEnabled(true);
    EXPECT_TRUE(tools->beautyEnabled());

    // Undo / redo
    workspace_->project()->undo();
    EXPECT_FALSE(tools->beautyEnabled());
    workspace_->project()->redo();
    EXPECT_TRUE(tools->beautyEnabled());

    // Save & reopen preserves everything
    const fs::path projPath = root_ / "beauty_test.cutpro";
    ASSERT_TRUE(workspace_->project()->saveProjectAsPath(QString::fromStdU16String(projPath.u16string())));
    ASSERT_TRUE(workspace_->project()->openProjectPath(QString::fromStdU16String(projPath.u16string())));
    const auto& seq = workspace_->project()->project().sequences.at(workspace_->project()->activeSequenceId());
    const core::Clip* loaded = nullptr;
    for (const auto& t : seq.tracks) {
        if (t.type == core::TrackType::Video && !t.clips.empty()) {
            loaded = &t.clips.front();
            break;
        }
    }
    ASSERT_NE(loaded, nullptr);
    EXPECT_TRUE(loaded->beauty.hasTracks());
    EXPECT_EQ(loaded->beauty.targetFaceId, 1);
    EXPECT_NEAR(loaded->beauty.face.smooth, 0.60f, 1e-4f);
    EXPECT_NEAR(loaded->beauty.darkCircles, 0.35f, 1e-4f);
    EXPECT_EQ(loaded->beauty.makeup.presetId, "everyday");

    // Template export strips tracks and per-file metadata
    core::TemplateManifest manifest;
    manifest.isTemplate = true;
    manifest.templateName = "Beauty Tpl";
    const auto tpl = core::exportProjectToTemplate(
        workspace_->project()->project(), manifest, {core::ClipId{clipId_.toStdString()}});
    ASSERT_TRUE(tpl.hasValue()) << tpl.error().message;
    const auto& tplSeq = tpl->templateProject.sequences.begin()->second;
    const core::Clip* tplClip = nullptr;
    for (const auto& t : tplSeq.tracks) {
        if (t.type == core::TrackType::Video && !t.clips.empty()) {
            tplClip = &t.clips.front();
            break;
        }
    }
    ASSERT_NE(tplClip, nullptr);
    EXPECT_FALSE(tplClip->beauty.hasTracks());
    EXPECT_NEAR(tplClip->beauty.face.smooth, 0.60f, 1e-4f);
}

} // namespace
} // namespace cutpro::app
