#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/span_fingerprint.h>
#include <cutpro/export/pipeline/preview_render.h>
#include <cutpro/media/decode/video_decoder.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/render/graph/render_graph_compiler.h>

#include "../media/synthetic_media_builder.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::export_engine {
namespace {

namespace fs = std::filesystem;

class PreviewRenderTest : public ::testing::Test {
protected:
    void SetUp() override {
        folder_ = fs::temp_directory_path() /
                  ("cutpro_preview_render_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(folder_);
    }
    void TearDown() override {
        std::error_code ec;
        fs::remove_all(folder_, ec);
    }

    // Every frame has a brightness of its own
    [[nodiscard]] std::shared_ptr<const core::SequenceSnapshot> timeline(std::uint32_t w, std::uint32_t h) {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = 320;
        cfg.height = 180;
        cfg.timeBase = AVRational{1, 30};
        std::vector<media::test::SyntheticFrameSpec> frames;
        for (int i = 0; i < 40; ++i) frames.push_back({i, 1, brightness(i), 128, 128});
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(folder_ / "steps.mkv", cfg, frames));
        auto probed = media::MediaProber::probeFile(folder_ / "steps.mkv", core::AssetId{"steps"});
        EXPECT_TRUE(probed.hasValue());

        core::Project p;
        p.assets.emplace(probed->asset.id, probed->asset);
        core::Clip clip;
        clip.id = core::ClipId{"c"};
        clip.source = core::MediaClipSource{core::AssetId{"steps"}};
        clip.timelineStart = core::RationalTime{0, core::kRate30};
        clip.duration = core::RationalTime{40, core::kRate30};
        core::Track track;
        track.id = core::TrackId{"v"};
        track.clips = {clip};
        core::Sequence s;
        s.id = core::SequenceId{"main"};
        s.width = w;
        s.height = h;
        s.defaultScalingMode = core::CanvasFitMode::Fill;
        s.tracks = {track};
        p.sequences.emplace(s.id, s);
        auto snap = core::SequenceSnapshot::create(p, s.id, 1);
        EXPECT_TRUE(snap.hasValue());
        return snap.value();
    }
    [[nodiscard]] static std::uint8_t brightness(int frame) { return static_cast<std::uint8_t>(40 + frame * 4); }

    fs::path folder_;
};

TEST_F(PreviewRenderTest, EveryFrameIsAtItsPlaceAndQuickToReach) {
    const auto snapshot = timeline(1280, 720);
    PreviewRenderStore store(folder_ / "renders", 1ULL << 30U);
    const core::FrameSpan span{10, 24};
    const std::string print = core::spanFingerprint(*snapshot, span);
    const auto made = renderPreview(*snapshot, span, print, store.fileFor(span, print));
    ASSERT_TRUE(made.hasValue()) << made.error().message;
    store.add(made.value());
    EXPECT_TRUE(store.has(span, print));

    const auto info = media::MediaProber::probeFile(made->file);
    ASSERT_TRUE(info.hasValue());
    EXPECT_EQ(info->asset.video->width, 1280U);
    EXPECT_FALSE(info->asset.audio.has_value());

    // What the clips themselves show at each frame
    auto source = media::VideoDecoder::open(folder_ / "steps.mkv");
    ASSERT_TRUE(source.hasValue());
    std::vector<int> live;
    for (std::int64_t frame = span.first; frame < span.end(); ++frame) {
        const auto drawn = render::RenderGraphCompiler::compileWithHints(
            *snapshot, core::RationalTime{frame, core::kRate30}, render::PreviewScale::Full,
            [&](const core::MediaAsset&, const core::RationalTime& at, bool) -> std::shared_ptr<const media::VideoFrame> {
                const auto picture = source.value()->decodeFrameAt(at);
                return picture ? picture.value() : nullptr;
            });
        ASSERT_EQ(drawn.layers.size(), 1U);
        live.push_back(drawn.layers[0].videoFrame->planeY[0]);
    }
    EXPECT_GE(live.back() - live.front(), 80);

    // Two real hardware decoders at once: they share one graphics device
    const auto read = [&](std::array<int, 6> order) {
        auto decoder = media::VideoDecoder::open(made->file);
        ASSERT_TRUE(decoder.hasValue());
        for (const int frame : order) {
            const auto picture = decoder.value()->decodeFrameAt(core::RationalTime{2 * frame + 1, core::Rational{60, 1}});
            ASSERT_TRUE(picture.hasValue()) << picture.error().message;
            const int seen = picture.value()->planeY[picture.value()->strideY * 360ULL + 640ULL];
            EXPECT_NEAR(seen, live[static_cast<std::size_t>(frame)], 2) << frame;
        }
    };
    std::thread other(read, std::array{23, 5, 6, 0, 17, 16});
    read({0, 1, 2, 15, 23, 4});
    other.join();
}

TEST_F(PreviewRenderTest, LargeAndUprightCanvasesAreMadeSmaller) {
    const auto snapshot = timeline(2160, 3840);
    const auto made = renderPreview(*snapshot, {0, 3}, "0000000000000000", folder_ / "upright.mp4");
    ASSERT_TRUE(made.hasValue()) << made.error().message;
    const auto info = media::MediaProber::probeFile(made->file);
    ASSERT_TRUE(info.hasValue());
    EXPECT_EQ(info->asset.video->width, 1080U);
    EXPECT_EQ(info->asset.video->height, 1920U);
}

TEST_F(PreviewRenderTest, StoppingLeavesNothingBehind) {
    const auto snapshot = timeline(640, 360);
    std::stop_source stop;
    const auto made = renderPreview(*snapshot, {0, 40}, "0000000000000001", folder_ / "renders" / "x.mp4",
                                    [&](const ExportProgress& p) {
                                        if (p.currentFrame >= 3) stop.request_stop();
                                    },
                                    stop.get_token());
    EXPECT_FALSE(made.hasValue());
    EXPECT_TRUE(fs::is_empty(folder_ / "renders"));
}

TEST_F(PreviewRenderTest, TheStoreFindsItsFilesAgainAndKeepsToItsLimit) {
    const fs::path at = folder_ / "renders";
    fs::create_directories(at);
    const auto put = [&](const fs::path& file, std::size_t bytes, int age) {
        std::ofstream(file, std::ios::binary) << std::string(bytes, 'x');
        fs::last_write_time(file, fs::file_time_type::clock::now() - std::chrono::minutes(age));
    };
    PreviewRenderStore names(at, 1);
    const std::string a = "00000000000000aa";
    put(names.fileFor({0, 300}, a), 400, 30);
    put(names.fileFor({300, 300}, a), 400, 20);
    put(names.fileFor({600, 300}, a), 400, 10);
    put(at / "render_0_300_00000000000000aa.mp4.tmp.3", 50, 5); // From a crash
    put(at / "render_x.mp4", 50, 5);
    put(at / "notes.txt", 50, 5); // Not ours

    PreviewRenderStore store(at, 1000);
    store.scan();
    EXPECT_FALSE(store.has({0, 300}, a)); // The oldest had to go
    EXPECT_TRUE(store.has({300, 300}, a));
    EXPECT_TRUE(store.has({600, 300}, a));
    EXPECT_EQ(store.usedBytes(), 800U);
    EXPECT_FALSE(fs::exists(at / "render_0_300_00000000000000aa.mp4.tmp.3"));
    EXPECT_FALSE(fs::exists(at / "render_x.mp4"));

    put(store.fileFor({900, 300}, a), 400, 0);
    store.add({{900, 300}, a, store.fileFor({900, 300}, a), 400});
    EXPECT_FALSE(store.has({300, 300}, a));
    EXPECT_EQ(store.usedBytes(), 800U);

    store.clear();
    EXPECT_TRUE(store.all().empty());
    EXPECT_TRUE(fs::exists(at / "notes.txt"));
}

TEST(PreviewPiecesTest, LeavesOutWhatIsDoneAndCutsTheRest) {
    using V = std::vector<core::FrameSpan>;
    EXPECT_EQ(piecesToRender({{0, 700}}, {}, 300), (V{{0, 300}, {300, 300}, {600, 100}}));
    EXPECT_EQ(piecesToRender({{0, 700}}, {{300, 300}, {100, 50}}, 300), (V{{0, 100}, {150, 150}, {600, 100}}));
    EXPECT_EQ(piecesToRender({{100, 100}, {500, 50}}, {{0, 150}, {490, 100}}, 300), (V{{150, 50}}));
    EXPECT_TRUE(piecesToRender({{100, 100}}, {{0, 1000}}, 300).empty());
}

} // namespace
} // namespace cutpro::export_engine
