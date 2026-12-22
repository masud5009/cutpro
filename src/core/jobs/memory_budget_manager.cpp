#include <cutpro/core/jobs/memory_budget_manager.h>

#include <algorithm>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__linux__)
#include <unistd.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#endif

namespace cutpro::core {

MemoryBudgetManager::MemoryBudgetManager(std::optional<std::uint64_t> systemRamBytesOverride) {
    resetToAutoDetected(systemRamBytesOverride);
}

std::uint64_t MemoryBudgetManager::detectTotalSystemMemoryBytes() noexcept {
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status) != 0 && status.ullTotalPhys > 0) {
        return static_cast<std::uint64_t>(status.ullTotalPhys);
    }
#elif defined(__linux__)
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long pageSize = sysconf(_SC_PAGESIZE);
    if (pages > 0 && pageSize > 0) {
        return static_cast<std::uint64_t>(pages) * static_cast<std::uint64_t>(pageSize);
    }
#elif defined(__APPLE__)
    std::uint64_t memBytes = 0;
    std::size_t len = sizeof(memBytes);
    if (sysctlbyname("hw.memsize", &memBytes, &len, nullptr, 0) == 0 && memBytes > 0) {
        return memBytes;
    }
#endif
    return 8ULL * kGiB;
}

MemoryBudgets MemoryBudgetManager::computeBudgetsForSystemRam(
    std::uint64_t totalRamBytes) noexcept {
    MemoryBudgets out;
    out.detectedSystemRamBytes = totalRamBytes;

    // Systems with <= 10 GiB usable physical RAM (covering 8 GB laptops after iGPU UMA carve-out)
    // use the strict 8 GB low-memory profile; 12–16+ GB systems use the 16 GB+ profile.
    if (totalRamBytes <= 10ULL * kGiB) {
        out.profile = MemoryProfile::Low8GB;
        out.frameCacheMaxBytes = static_cast<std::size_t>(256ULL * kMiB);
        out.gpuTexturePoolMaxBytes = static_cast<std::size_t>(192ULL * kMiB);
        out.thumbnailCacheMaxBytes = static_cast<std::size_t>(64ULL * kMiB);
        out.waveformAndAudioCacheMaxBytes = static_cast<std::size_t>(64ULL * kMiB);
        out.workingSetCeilingBytes = static_cast<std::size_t>(1536ULL * kMiB);
    } else {
        out.profile = MemoryProfile::Standard16GBPlus;
        out.frameCacheMaxBytes = static_cast<std::size_t>(512ULL * kMiB);
        out.gpuTexturePoolMaxBytes = static_cast<std::size_t>(384ULL * kMiB);
        out.thumbnailCacheMaxBytes = static_cast<std::size_t>(128ULL * kMiB);
        out.waveformAndAudioCacheMaxBytes = static_cast<std::size_t>(128ULL * kMiB);
        out.workingSetCeilingBytes = static_cast<std::size_t>(3072ULL * kMiB);
    }
    return out;
}

MemoryBudgets MemoryBudgetManager::currentBudgets() const {
    std::scoped_lock lock(mutex_);
    return budgets_;
}

void MemoryBudgetManager::setCustomBudgets(MemoryBudgets customBudgets) {
    constexpr std::size_t kMinBucketBytes = static_cast<std::size_t>(8ULL * kMiB);
    customBudgets.profile = MemoryProfile::Custom;
    customBudgets.frameCacheMaxBytes = std::max(kMinBucketBytes, customBudgets.frameCacheMaxBytes);
    customBudgets.gpuTexturePoolMaxBytes =
        std::max(kMinBucketBytes, customBudgets.gpuTexturePoolMaxBytes);
    customBudgets.thumbnailCacheMaxBytes =
        std::max(kMinBucketBytes, customBudgets.thumbnailCacheMaxBytes);
    customBudgets.waveformAndAudioCacheMaxBytes =
        std::max(kMinBucketBytes, customBudgets.waveformAndAudioCacheMaxBytes);

    std::scoped_lock lock(mutex_);
    if (customBudgets.detectedSystemRamBytes == 0) {
        customBudgets.detectedSystemRamBytes = budgets_.detectedSystemRamBytes;
    }
    budgets_ = customBudgets;
}

void MemoryBudgetManager::resetToAutoDetected(
    std::optional<std::uint64_t> systemRamBytesOverride) {
    const std::uint64_t ramBytes = systemRamBytesOverride.has_value()
                                       ? *systemRamBytesOverride
                                       : detectTotalSystemMemoryBytes();
    const MemoryBudgets computed = computeBudgetsForSystemRam(ramBytes);
    std::scoped_lock lock(mutex_);
    budgets_ = computed;
}

} // namespace cutpro::core
