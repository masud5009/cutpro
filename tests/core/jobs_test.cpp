#include <cutpro/core/jobs/memory_budget_manager.h>
#include <cutpro/core/jobs/scrub_coalescer.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>

namespace {

using namespace cutpro::core;

TEST(MemoryBudgetManagerTest, AdaptiveProfilesAndCustomOverrides) {
    // 8 GB (and 7.4 GB UMA iGPU laptop) -> Low8GB profile
    const auto b7 = MemoryBudgetManager::computeBudgetsForSystemRam(7ULL * MemoryBudgetManager::kGiB);
    const auto b8 = MemoryBudgetManager::computeBudgetsForSystemRam(8ULL * MemoryBudgetManager::kGiB);
    EXPECT_EQ(b7.profile, MemoryProfile::Low8GB);
    EXPECT_EQ(b8.profile, MemoryProfile::Low8GB);
    EXPECT_EQ(b8.frameCacheMaxBytes, 256ULL * MemoryBudgetManager::kMiB);
    EXPECT_EQ(b8.gpuTexturePoolMaxBytes, 192ULL * MemoryBudgetManager::kMiB);
    EXPECT_EQ(b8.combinedThumbAndWaveformMaxBytes(), 128ULL * MemoryBudgetManager::kMiB);
    EXPECT_EQ(b8.workingSetCeilingBytes, 1536ULL * MemoryBudgetManager::kMiB);

    // 16 GB (and 15 GB UMA iGPU laptop) -> Standard16GBPlus profile
    const auto b16 =
        MemoryBudgetManager::computeBudgetsForSystemRam(16ULL * MemoryBudgetManager::kGiB);
    EXPECT_EQ(b16.profile, MemoryProfile::Standard16GBPlus);
    EXPECT_EQ(b16.frameCacheMaxBytes, 512ULL * MemoryBudgetManager::kMiB);
    EXPECT_EQ(b16.gpuTexturePoolMaxBytes, 384ULL * MemoryBudgetManager::kMiB);
    EXPECT_EQ(b16.workingSetCeilingBytes, 3072ULL * MemoryBudgetManager::kMiB);

    // Live OS RAM detection + custom override + reset
    MemoryBudgetManager mgr(8ULL * MemoryBudgetManager::kGiB);
    EXPECT_GT(MemoryBudgetManager::detectTotalSystemMemoryBytes(), 0ULL);
    EXPECT_EQ(mgr.currentBudgets().profile, MemoryProfile::Low8GB);

    MemoryBudgets custom = mgr.currentBudgets();
    custom.frameCacheMaxBytes = 320ULL * MemoryBudgetManager::kMiB;
    mgr.setCustomBudgets(custom);
    EXPECT_EQ(mgr.currentBudgets().profile, MemoryProfile::Custom);
    EXPECT_EQ(mgr.currentBudgets().frameCacheMaxBytes, 320ULL * MemoryBudgetManager::kMiB);

    mgr.resetToAutoDetected(16ULL * MemoryBudgetManager::kGiB);
    EXPECT_EQ(mgr.currentBudgets().profile, MemoryProfile::Standard16GBPlus);
}

TEST(ScrubCoalescerTest, TimeoutPreservesGenerationAndStopLeavesPendingWork) {
    ScrubCoalescer queue;
    const auto first = queue.submit(SequenceId{"idle"}, RationalTime{0, kRate30});
    const auto active = queue.waitForLatest({}, std::chrono::milliseconds(0));
    ASSERT_TRUE(active);
    EXPECT_FALSE(queue.waitForLatest({}, std::chrono::milliseconds(2)));
    EXPECT_TRUE(queue.isCurrent(first));
    EXPECT_FALSE(active->stopToken.stop_requested());
    const auto next = queue.submit(SequenceId{"idle"}, RationalTime{1, kRate30});
    std::stop_source stop;
    stop.request_stop();
    EXPECT_FALSE(queue.waitForLatest(stop.get_token(), std::chrono::seconds(1)));
    const auto resumed = queue.waitForLatest({}, std::chrono::milliseconds(0));
    ASSERT_TRUE(resumed);
    EXPECT_EQ(resumed->generation, next);
}

TEST(ScrubCoalescerTest, SupersedesIntermediateRequestsAndCancelsStaleTokens) {
    ScrubCoalescer coalescer;
    const SequenceId seqId{"seq_scrub"};
    const Rational fps = kRate30;

    const auto g1 = coalescer.submit(seqId, RationalTime{10, fps});
    const auto popped1 = coalescer.tryPopLatest();
    ASSERT_TRUE(popped1.has_value());
    EXPECT_EQ(popped1->generation, g1);
    EXPECT_FALSE(popped1->stopToken.stop_requested());

    // Submit 3 rapid scrubs while g1 is "in-flight": g1's stopToken must trip immediately,
    // and tryPopLatest() must skip g2 and g3, returning ONLY g4!
    const auto g2 = coalescer.submit(seqId, RationalTime{20, fps});
    EXPECT_TRUE(popped1->stopToken.stop_requested());
    EXPECT_FALSE(coalescer.isCurrent(g1));

    const auto g3 = coalescer.submit(seqId, RationalTime{30, fps});
    const auto g4 = coalescer.submit(seqId, RationalTime{95, fps});
    (void)g2;
    (void)g3;

    const auto latest = coalescer.tryPopLatest();
    ASSERT_TRUE(latest.has_value());
    EXPECT_EQ(latest->generation, g4);
    EXPECT_EQ(latest->targetTime, RationalTime(95, fps));
    EXPECT_TRUE(coalescer.isCurrent(g4));
    EXPECT_FALSE(coalescer.tryPopLatest().has_value());

    // Verify blocking waitForLatest wakes cleanly on submit and stop_token
    std::atomic<std::int64_t> observedFrame{-1};
    std::jthread worker([&](std::stop_token st) {
        while (auto req = coalescer.waitForLatest(st)) {
            observedFrame.store(req->targetTime.value(), std::memory_order_release);
        }
    });

    (void)coalescer.submit(seqId, RationalTime{142, fps});
    for (int i = 0; i < 200 && observedFrame.load(std::memory_order_acquire) != 142; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    EXPECT_EQ(observedFrame.load(std::memory_order_acquire), 142);

    coalescer.cancelAll();
    EXPECT_FALSE(coalescer.isCurrent(g4));
}

} // namespace
