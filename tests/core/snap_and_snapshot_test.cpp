#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/core/timeline/snap_index.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <gtest/gtest.h>

#include <atomic>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace cutpro::core;

const Rational kFps = kRate30;

RationalTime frames(std::int64_t f) {
    return RationalTime{f, kFps};
}

TEST(SnapIndexTest, EmptyExactThresholdTieBreakingAndExclusions) {
    Sequence seq;
    seq.id = SequenceId{"seq_snap"};
    seq.frameRate = kFps;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;

    // Empty sequence without origin
    SnapBuildOptions emptyOpts;
    emptyOpts.includeOrigin = false;
    const SnapIndex emptyIdx = SnapIndex::build(seq, emptyOpts);
    EXPECT_TRUE(emptyIdx.empty());
    EXPECT_FALSE(emptyIdx.findNearest(frames(10), frames(5)).has_value());

    // Populate clips [20, 60) and [100, 140), playhead at 60, custom marker at 80
    Clip c1;
    c1.id = ClipId{"c1"};
    c1.timelineStart = frames(20);
    c1.duration = frames(40);
    Clip c2;
    c2.id = ClipId{"c2"};
    c2.timelineStart = frames(100);
    c2.duration = frames(40);
    v1.clips = {c1, c2};
    seq.tracks.push_back(v1);

    SnapBuildOptions opts;
    opts.includeOrigin = true;
    opts.playheadTime = frames(60); // collides with c1 ClipOut (60) -> Playhead priority wins!
    opts.customMarkers.push_back(SnapCandidate{frames(80), SnapPointKind::Marker, {}, {}, "Beat 1"});

    const SnapIndex idx = SnapIndex::build(seq, opts);
    // Candidates: 0 (Origin), 20 (ClipIn), 60 (Playhead), 80 (Marker), 100 (ClipIn), 140 (ClipOut)
    EXPECT_EQ(idx.size(), 6u);

    // Exact hit at 60 returns Playhead (priority over ClipOut)
    const auto hit60 = idx.findNearest(frames(60), frames(5));
    ASSERT_TRUE(hit60.has_value());
    EXPECT_EQ(hit60->snappedTime, frames(60));
    EXPECT_EQ(hit60->signedDelta, frames(0));
    EXPECT_EQ(hit60->target.kind, SnapPointKind::Playhead);

    // Within threshold: query 23 with threshold 5 -> snaps to 20 (delta = -3)
    const auto hitNear20 = idx.findNearest(frames(23), frames(5));
    ASSERT_TRUE(hitNear20.has_value());
    EXPECT_EQ(hitNear20->snappedTime, frames(20));
    EXPECT_EQ(hitNear20->signedDelta, frames(-3));
    EXPECT_EQ(hitNear20->target.clipId, ClipId{"c1"});

    // Outside threshold: query 40 with threshold 10 -> nearest are 20 (dist 20) and 60 (dist 20) -> nullopt
    EXPECT_FALSE(idx.findNearest(frames(40), frames(10)).has_value());

    // Exact tie-breaking: query 70 with threshold 15 -> equidistant (10f) from 60 and 80 -> chooses earlier (60)!
    const auto tieHit = idx.findNearest(frames(70), frames(15));
    ASSERT_TRUE(tieHit.has_value());
    EXPECT_EQ(tieHit->snappedTime, frames(60));

    // Excluded clip IDs: excluding c1 drops 20 while keeping Playhead at 60
    opts.excludedClipIds.insert(ClipId{"c1"});
    const SnapIndex filteredIdx = SnapIndex::build(seq, opts);
    EXPECT_FALSE(filteredIdx.findNearest(frames(22), frames(5)).has_value());
}

TEST(SequenceSnapshotTest, ConcurrentSingleWriterFourReadersStressTest) {
    const bool lockFree = SequenceSnapshotPublisher::isAtomicSharedPtrLockFree();
    std::cout << "[SequenceSnapshotPublisher] std::atomic<std::shared_ptr<const SequenceSnapshot>>::is_lock_free() = "
              << (lockFree ? "true" : "false") << "\n";

    Project proj;
    MediaAsset asset;
    asset.id = AssetId{"asset_1"};
    asset.name = "Source";
    asset.kind = MediaKind::VideoAudio;
    asset.duration = frames(10000);
    proj.assets.emplace(asset.id, asset);

    Sequence childSeq;
    childSeq.id = SequenceId{"seq_child"};
    childSeq.name = "Child";
    childSeq.frameRate = kFps;
    Track childTrack;
    childTrack.id = TrackId{"cv1"};
    Clip childSolid;
    childSolid.id = ClipId{"child_solid"};
    childSolid.source = SolidColorSource{};
    childSolid.timelineStart = frames(0);
    childSolid.duration = frames(60);
    childTrack.clips.push_back(childSolid);
    childSeq.tracks.push_back(childTrack);
    proj.sequences.emplace(childSeq.id, childSeq);

    Sequence mainSeq;
    mainSeq.id = SequenceId{"seq_main"};
    mainSeq.name = "Main";
    mainSeq.frameRate = kFps;
    Track v1;
    v1.id = TrackId{"v1"};
    v1.magnetic = true;
    Clip nestedRef;
    nestedRef.id = ClipId{"nested_0"};
    nestedRef.source = SequenceClipSource{childSeq.id};
    nestedRef.timelineStart = frames(0);
    nestedRef.duration = frames(60);
    v1.clips.push_back(nestedRef);
    mainSeq.tracks.push_back(v1);
    proj.sequences.emplace(mainSeq.id, mainSeq);

    SequenceSnapshotPublisher publisher;
    const auto initialSnap = publisher.publish(proj, mainSeq.id);
    ASSERT_TRUE(initialSnap.hasValue());
    EXPECT_EQ(initialSnap.value()->version(), 1u);
    ASSERT_NE(initialSnap.value()->findAsset(asset.id), nullptr);
    ASSERT_NE(initialSnap.value()->findNestedSequence(childSeq.id), nullptr);

    std::atomic<bool> writerFinished{false};
    std::atomic<std::uint64_t> totalReaderQueries{0};
    std::atomic<std::uint64_t> invariantViolations{0};

    // Spawn 4 concurrent reader threads querying snapshots continuously without serializing on GTest locks
    constexpr int kReaderCount = 4;
    std::vector<std::thread> readers;
    readers.reserve(kReaderCount);
    for (int r = 0; r < kReaderCount; ++r) {
        readers.emplace_back([&]() {
            std::uint64_t lastSeenVersion = 0;
            std::uint64_t localQueries = 0;

            while (!writerFinished.load(std::memory_order_acquire) || localQueries < 50) {
                const auto snap = publisher.acquire();
                if (snap == nullptr) {
                    invariantViolations.fetch_add(1, std::memory_order_relaxed);
                    break;
                }

                const std::uint64_t ver = snap->version();
                if (ver < lastSeenVersion) {
                    invariantViolations.fetch_add(1, std::memory_order_relaxed);
                    break;
                }
                lastSeenVersion = ver;

                // Verify sorted, non-overlapping track invariant and O(1) findClip index
                for (const TrackSnapshot& tr : snap->tracks()) {
                    const auto& clips = tr.clips();
                    for (std::size_t i = 0; i < clips.size(); ++i) {
                        if (!(clips[i].duration > frames(0))) {
                            invariantViolations.fetch_add(1, std::memory_order_relaxed);
                        }
                        if (i > 0 && clips[i - 1].timelineRange().end() > clips[i].timelineStart) {
                            invariantViolations.fetch_add(1, std::memory_order_relaxed);
                        }
                        const auto found = snap->findClip(clips[i].id);
                        if (!found.has_value() || found->clip->id != clips[i].id) {
                            invariantViolations.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                }

                // Exercise clipsAt() and activeClipsInRange()
                const auto atMid = snap->clipsAt(frames(45));
                for (const auto& ref : atMid) {
                    if (ref.clip == nullptr || !ref.clip->timelineRange().contains(frames(45))) {
                        invariantViolations.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                const auto inWindow =
                    snap->activeClipsInRange(TimeRange{frames(10), frames(150)});
                for (const auto& ref : inWindow) {
                    if (ref.clip == nullptr || ref.track == nullptr) {
                        invariantViolations.fetch_add(1, std::memory_order_relaxed);
                    }
                }

                ++localQueries;
                if ((localQueries & 7ULL) == 0ULL) {
                    std::this_thread::yield();
                }
            }
            totalReaderQueries.fetch_add(localQueries, std::memory_order_relaxed);
        });
    }

    // Writer thread performs 120 rapid timeline mutations (Insert, Overwrite, Split, Trim, Undo/Redo) & publishes snapshots
    CommandStack stack(/*maxHistoryDepth=*/64);
    constexpr int kTotalMutations = 120;
    for (int step = 1; step <= kTotalMutations; ++step) {
        const std::string cid = "dyn_clip_" + std::to_string(step);
        Clip c;
        c.id = ClipId{cid};
        c.name = cid;
        c.source = MediaClipSource{asset.id};
        c.timelineStart = frames((step % 9) * 20);
        c.duration = frames(30);
        c.sourceIn = frames(step * 2);

        if (step % 4 == 0) {
            ASSERT_TRUE(stack.execute(
                std::make_unique<OverwriteClipCommand>(mainSeq.id, TrackId{"v1"}, c), proj));
        } else {
            ASSERT_TRUE(stack.execute(
                std::make_unique<InsertClipCommand>(mainSeq.id, TrackId{"v1"}, c), proj));
        }

        if (step % 6 == 0) {
            (void)stack.execute(
                std::make_unique<TrimClipCommand>(mainSeq.id, ClipId{cid}, TrimEdge::Out, frames(5)),
                proj);
        }
        if (step % 9 == 0 && stack.canUndo()) {
            ASSERT_TRUE(stack.undo(proj));
        }
        if (step % 13 == 0 && stack.canRedo()) {
            ASSERT_TRUE(stack.redo(proj));
        }

        const auto pubRes = publisher.publish(proj, mainSeq.id);
        ASSERT_TRUE(pubRes.hasValue()) << pubRes.error().message;
    }

    writerFinished.store(true, std::memory_order_release);
    for (std::thread& t : readers) {
        t.join();
    }

    EXPECT_EQ(invariantViolations.load(), 0ULL);
    EXPECT_EQ(publisher.latestPublishedVersion(), static_cast<std::uint64_t>(kTotalMutations + 1));
    EXPECT_GT(totalReaderQueries.load(), 0ULL);
}

} // namespace
