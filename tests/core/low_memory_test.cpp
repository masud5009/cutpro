#include <cutpro/core/jobs/adaptive_quality.h>
#include <cutpro/core/jobs/memory_pressure.h>
#include <cutpro/core/jobs/preview_load.h>
#include <cutpro/core/timeline/preview_detail.h>
#include <cutpro/core/timeline/span_fingerprint.h>

#include <gtest/gtest.h>

#include <functional>

namespace cutpro::core {
namespace {

constexpr std::uint64_t kGiB = MemoryBudgetManager::kGiB;
constexpr std::uint64_t kMiB = MemoryBudgetManager::kMiB;

[[nodiscard]] MediaAsset video(const char* id, std::uint32_t w, std::uint32_t h, Rational fps = kRate30) {
    MediaAsset out;
    out.id = AssetId{id};
    out.filePath = std::string("C:/media/") + id + ".mp4";
    out.duration = RationalTime{3000, kRate30};
    out.video = VideoStreamInfo{};
    out.video->width = w;
    out.video->height = h;
    out.video->nominalFps = fps;
    out.video->pixelFormat = "yuv420p";
    return out;
}

[[nodiscard]] Clip clipOf(const char* id, const char* asset, std::int64_t start, std::int64_t frames) {
    Clip out;
    out.id = ClipId{id};
    out.source = MediaClipSource{AssetId{asset}};
    out.timelineStart = RationalTime{start, kRate30};
    out.duration = RationalTime{frames, kRate30};
    return out;
}

// Two video tracks: "big" (4K) for 10 s on the lower one, "small" (1080p) from 20 s to 30 s on both
[[nodiscard]] Project timeline() {
    Project p;
    for (const MediaAsset& a : {video("big", 3840, 2160), video("small", 1920, 1080)}) {
        p.assets.emplace(a.id, a);
    }
    Sequence s;
    s.id = SequenceId{"main"};
    Track lower;
    lower.id = TrackId{"v1"};
    lower.clips = {clipOf("a", "big", 0, 300), clipOf("b", "small", 600, 300)};
    Track upper;
    upper.id = TrackId{"v2"};
    upper.clips = {clipOf("c", "small", 600, 300)};
    s.tracks = {lower, upper};
    p.sequences.emplace(s.id, s);
    p.activeSequenceId = s.id;
    return p;
}

[[nodiscard]] std::shared_ptr<const SequenceSnapshot> snap(const Project& p, std::uint64_t version = 1) {
    auto made = SequenceSnapshot::create(p, SequenceId{"main"}, version);
    EXPECT_TRUE(made.hasValue());
    return made ? made.value() : nullptr;
}

TEST(AdaptiveQualityTest, GetsCoarserWhileFramesAreLostAndFinerAfterACalmWhile) {
    AdaptiveQuality q;
    double now = 0.0;
    const auto play = [&](double seconds, std::int64_t step) {
        for (const double end = now + seconds; now < end; now += static_cast<double>(step) / 30.0) {
            (void)q.onFrame(step, now);
        }
        return q.level();
    };
    EXPECT_EQ(play(3.0, 1), 0); // Every frame shown
    EXPECT_EQ(play(1.0, 3), 1); // Two of three lost
    EXPECT_EQ(play(1.0, 3), 2);
    EXPECT_EQ(play(5.0, 3), 2); // There is nothing coarser
    EXPECT_EQ(play(2.0, 1), 2); // Not at once
    EXPECT_EQ(play(4.5, 1), 1);
    EXPECT_EQ(play(6.0, 1), 0);
}

TEST(AdaptiveQualityTest, WaitsLongerAfterAStepThatDidNotHold) {
    AdaptiveQuality q;
    double now = 0.0;
    int changes = 0;
    int last = 0;
    // Only half the size plays without loss
    while (now < 60.0) {
        const std::int64_t step = q.level() == 0 ? 2 : 1;
        const int level = q.onFrame(step, now);
        changes += level != last ? 1 : 0;
        last = level;
        now += static_cast<double>(step) / 30.0;
    }
    EXPECT_LE(changes, 9); // Without it: about twice as many
    EXPECT_GE(changes, 3);
}

TEST(AdaptiveQualityTest, JumpsAndPausesAreNotLostFrames) {
    AdaptiveQuality q;
    for (int i = 0; i < 40; ++i) {
        q.restart();
        EXPECT_EQ(q.onFrame(0, i * 10.0), 0);
        EXPECT_EQ(q.onFrame(-500, i * 10.0 + 1.0), 0);
    }
}

TEST(MemoryGovernorTest, GivesBackAtOnceAndTakesAgainOnlyAfterACalmWhile) {
    const MemoryBudgets base = MemoryBudgetManager::computeBudgetsForSystemRam(8 * kGiB);
    MemoryGovernor g(base);
    const MemoryReading fine{8 * kGiB, 4 * kGiB, 700 * kMiB};
    const MemoryReading tight{8 * kGiB, 700 * kMiB, 700 * kMiB};
    const MemoryReading critical{8 * kGiB, 300 * kMiB, 700 * kMiB};

    EXPECT_EQ(g.update(fine, 0.0), MemoryLevel::Normal);
    EXPECT_EQ(g.budgets(), base);
    EXPECT_EQ(g.update(tight, 2.0), MemoryLevel::Tight);
    EXPECT_EQ(g.budgets().frameCacheMaxBytes, base.frameCacheMaxBytes / 2);
    EXPECT_EQ(g.update(critical, 4.0), MemoryLevel::Critical);
    EXPECT_EQ(g.budgets().frameCacheMaxBytes, base.frameCacheMaxBytes / 4);
    EXPECT_EQ(g.budgets().gpuTexturePoolMaxBytes, 128 * kMiB); // Enough for a frame

    EXPECT_EQ(g.update(fine, 6.0), MemoryLevel::Critical);
    EXPECT_EQ(g.update(fine, 17.0), MemoryLevel::Tight);
    EXPECT_EQ(g.update(tight, 19.0), MemoryLevel::Tight); // The calm begins anew
    EXPECT_EQ(g.update(fine, 21.0), MemoryLevel::Tight);
    EXPECT_EQ(g.update(fine, 30.0), MemoryLevel::Tight);
    EXPECT_EQ(g.update(fine, 32.0), MemoryLevel::Normal);
}

TEST(MemoryGovernorTest, KeepsItsOwnLimitAlsoWhenTheComputerHasPlenty) {
    MemoryGovernor g(MemoryBudgetManager::computeBudgetsForSystemRam(8 * kGiB));
    EXPECT_EQ(g.update({8 * kGiB, 5 * kGiB, 1350 * kMiB}, 0.0), MemoryLevel::Tight);
    EXPECT_EQ(g.update({8 * kGiB, 5 * kGiB, 1600 * kMiB}, 2.0), MemoryLevel::Critical);
    // Just enough room now, but not once the caches have grown again
    for (double t = 4.0; t < 60.0; t += 2.0) {
        EXPECT_EQ(g.update({8 * kGiB, 5 * kGiB, 1450 * kMiB}, t), MemoryLevel::Critical);
    }
}

TEST(MemoryGovernorTest, ReadsTheComputer) {
    const MemoryReading r = readSystemMemory();
    EXPECT_GT(r.totalBytes, kGiB);
    EXPECT_GT(r.availableBytes, 0U);
    EXPECT_LT(r.availableBytes, r.totalBytes);
    EXPECT_GT(r.ownBytes, kMiB);
}

TEST(ProxyChoiceTest, HeavyClipsGetACopy) {
    const auto wants = [](const MediaAsset& a, ProxyMode m, bool small = true) { return wantsProxy(a, m, small); };
    EXPECT_TRUE(wants(video("x", 3840, 2160), ProxyMode::HeavyOnly));
    EXPECT_TRUE(wants(video("x", 2160, 3840), ProxyMode::HeavyOnly, false));
    EXPECT_FALSE(wants(video("x", 1920, 1080), ProxyMode::HeavyOnly));
    EXPECT_TRUE(wants(video("x", 1920, 1080, Rational{60, 1}), ProxyMode::HeavyOnly));
    EXPECT_FALSE(wants(video("x", 1920, 1080, Rational{60, 1}), ProxyMode::HeavyOnly, false));
    MediaAsset tenBit = video("x", 1920, 1080);
    tenBit.video->pixelFormat = "yuv420p10le";
    EXPECT_TRUE(wants(tenBit, ProxyMode::HeavyOnly));
    EXPECT_TRUE(wants(video("x", 1920, 1080), ProxyMode::All));
    EXPECT_FALSE(wants(video("x", 960, 540), ProxyMode::All));
    EXPECT_FALSE(wants(video("x", 540, 960), ProxyMode::All));
    EXPECT_FALSE(wants(video("x", 3840, 2160), ProxyMode::Off));
    MediaAsset picture = video("x", 6000, 4000);
    picture.kind = MediaKind::Image;
    EXPECT_FALSE(wants(picture, ProxyMode::All));
}

TEST(PreviewShrinkTest, DecodesNoMoreThanTheCanvasShows) {
    Project p = timeline();
    EXPECT_EQ(previewShrinks(*snap(p)), (std::unordered_map<AssetId, int>{{AssetId{"big"}, 2}}));

    Clip& big = p.sequences.begin()->second.tracks[0].clips[0];
    big.transform.scale.setStaticValue(Vec2{0.5f, 0.5f});
    EXPECT_EQ(previewShrinks(*snap(p)).at(AssetId{"big"}), 4);
    // Zoomed in at any time: every detail counts
    big.transform.scale.setKeyframes({{RationalTime{0, kRate30}, Vec2{1.0f, 1.0f}}, {RationalTime{90, kRate30}, Vec2{2.0f, 2.0f}}});
    EXPECT_TRUE(previewShrinks(*snap(p)).empty());
}

TEST(HeavySpansTest, FindsTheSlowParts) {
    Project p = timeline();
    Sequence& s = p.sequences.begin()->second;
    s.tracks[0].clips[0].cleanup.noiseReduction = 0.5f;
    EXPECT_EQ(heavySpans(*snap(p), true), (std::vector<FrameSpan>{{0, 300}}));

    p.assets.at(AssetId{"big"}).proxy.status = ProxyStatus::Ready;
    EXPECT_TRUE(heavySpans(*snap(p), true).empty());
    EXPECT_EQ(heavySpans(*snap(p), false).size(), 1U); // The copies are switched off

    s.tracks[0].visible = false;
    EXPECT_TRUE(heavySpans(*snap(p), false).empty());
}

TEST(SpanFingerprintTest, ChangesWithThePictureAndOnlyWithIt) {
    const FrameSpan span{600, 150};
    const std::string before = spanFingerprint(*snap(timeline()), span);
    ASSERT_EQ(before.size(), 16U);
    EXPECT_EQ(spanFingerprint(*snap(timeline(), 7), span), before); // Another version, the same content

    const auto after = [&](const std::function<void(Project&, Sequence&)>& change) {
        Project p = timeline();
        change(p, p.sequences.begin()->second);
        return spanFingerprint(*snap(p), span);
    };
    // What cannot be seen in these frames
    EXPECT_EQ(after([](Project&, Sequence& s) { s.tracks[0].clips[0].opacity.setStaticValue(0.2f); }), before);
    EXPECT_EQ(after([](Project&, Sequence& s) { s.tracks[0].clips[1].name = "Renamed"; }), before);
    EXPECT_EQ(after([](Project&, Sequence& s) { s.tracks[0].clips[1].audioSettings.gainDb.setStaticValue(-6.0f); }), before);
    EXPECT_EQ(after([](Project& p, Sequence&) { p.assets.at(AssetId{"small"}).proxy.status = ProxyStatus::Ready; }), before);
    EXPECT_NE(spanFingerprint(*snap(timeline()), span, true), before); // Read from small copies
    // What can
    EXPECT_NE(after([](Project&, Sequence& s) { s.tracks[0].clips[1].opacity.setStaticValue(0.2f); }), before);
    EXPECT_NE(after([](Project&, Sequence& s) { s.tracks[1].visible = false; }), before);
    EXPECT_NE(after([](Project&, Sequence& s) { s.tracks[1].clips[0].sourceIn = RationalTime{5, kRate30}; }), before);
    EXPECT_NE(after([](Project&, Sequence& s) { s.width = 1080; }), before);
    EXPECT_NE(spanFingerprint(*snap(timeline()), {600, 149}), before);
}

TEST(SpanFingerprintTest, LooksIntoNestedSequences) {
    const auto of = [](float opacity) {
        Project p = timeline();
        Sequence inner;
        inner.id = SequenceId{"inner"};
        Track t;
        t.id = TrackId{"n1"};
        t.clips = {clipOf("n", "small", 0, 300)};
        t.clips[0].opacity.setStaticValue(opacity);
        inner.tracks = {t};
        p.sequences.emplace(inner.id, inner);
        p.sequences.at(SequenceId{"main"}).tracks[1].clips[0].source = SequenceClipSource{inner.id};
        return spanFingerprint(*snap(p), {600, 30});
    };
    EXPECT_EQ(of(1.0f), of(1.0f));
    EXPECT_NE(of(1.0f), of(0.5f));
}

} // namespace
} // namespace cutpro::core
