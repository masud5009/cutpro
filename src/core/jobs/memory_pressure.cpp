#include <cutpro/core/jobs/memory_pressure.h>

#include <algorithm>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// After windows.h
#include <psapi.h>
#elif defined(__linux__)
#include <cstdio>
#include <unistd.h>
#endif

namespace cutpro::core {

namespace {

[[nodiscard]] std::size_t cachesOf(const MemoryBudgets& b) noexcept {
    return b.frameCacheMaxBytes + b.gpuTexturePoolMaxBytes;
}

} // namespace

MemoryReading readSystemMemory() noexcept {
    MemoryReading out;
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status) != 0) {
        out.totalBytes = status.ullTotalPhys;
        out.availableBytes = status.ullAvailPhys;
    }
    PROCESS_MEMORY_COUNTERS_EX own{};
    own.cb = sizeof(own);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&own), sizeof(own)) != 0) {
        out.ownBytes = own.PrivateUsage;
    }
#elif defined(__linux__)
    const auto pageSize = static_cast<std::uint64_t>(std::max(0L, sysconf(_SC_PAGESIZE)));
    out.totalBytes = static_cast<std::uint64_t>(std::max(0L, sysconf(_SC_PHYS_PAGES))) * pageSize;
    out.availableBytes = static_cast<std::uint64_t>(std::max(0L, sysconf(_SC_AVPHYS_PAGES))) * pageSize;
    if (std::FILE* file = std::fopen("/proc/self/statm", "r")) {
        unsigned long long size = 0;
        unsigned long long resident = 0;
        if (std::fscanf(file, "%llu %llu", &size, &resident) == 2) {
            out.ownBytes = resident * pageSize;
        }
        std::fclose(file);
    }
#endif
    return out;
}

MemoryLevel MemoryGovernor::levelOf(const MemoryReading& reading) const noexcept {
    const auto ceiling = static_cast<double>(budgets_.workingSetCeilingBytes);
    const auto own = static_cast<double>(reading.ownBytes);
    if (own > ceiling) {
        return MemoryLevel::Critical;
    }
    MemoryLevel level = own > 0.75 * ceiling ? MemoryLevel::Tight : MemoryLevel::Normal;
    if (reading.totalBytes > 0) { // Otherwise the system did not say
        const auto total = static_cast<double>(reading.totalBytes);
        const auto free = static_cast<double>(reading.availableBytes);
        if (free < 0.05 * total) {
            return MemoryLevel::Critical;
        }
        if (free < 0.11 * total) {
            level = MemoryLevel::Tight;
        }
    }
    return level;
}

MemoryBudgets MemoryGovernor::budgetsFor(MemoryLevel level) const noexcept {
    MemoryBudgets out = budgets_;
    const std::size_t divisor = level == MemoryLevel::Critical ? 4 : level == MemoryLevel::Tight ? 2 : 1;
    // Never so little that one picture of a few layers does not fit, or its textures would be made anew
    // for every frame. But never more than before.
    const auto share = [divisor](std::size_t bytes, std::uint64_t floorMiB) {
        return std::min(bytes, std::max(bytes / divisor, static_cast<std::size_t>(floorMiB * MemoryBudgetManager::kMiB)));
    };
    out.frameCacheMaxBytes = share(out.frameCacheMaxBytes, 64);
    out.gpuTexturePoolMaxBytes = share(out.gpuTexturePoolMaxBytes, 128);
    out.thumbnailCacheMaxBytes = share(out.thumbnailCacheMaxBytes, 16);
    out.waveformAndAudioCacheMaxBytes = share(out.waveformAndAudioCacheMaxBytes, 16);
    return out;
}

MemoryLevel MemoryGovernor::update(const MemoryReading& reading, double nowSeconds) noexcept {
    const MemoryLevel now = levelOf(reading);
    if (now > level_) {
        level_ = now;
        calmSince_ = -1.0;
        return level_;
    }
    if (level_ == MemoryLevel::Normal) {
        return level_;
    }
    // Would there still be enough after the caches have grown again?
    const auto better = static_cast<MemoryLevel>(static_cast<int>(level_) - 1);
    const std::uint64_t grows = cachesOf(budgetsFor(better)) - cachesOf(budgetsFor(level_));
    MemoryReading later = reading;
    later.ownBytes += grows + grows / 2;
    later.availableBytes -= std::min(later.availableBytes, grows + grows / 2);
    if (levelOf(later) > better) {
        calmSince_ = -1.0;
    } else if (calmSince_ < 0.0) {
        calmSince_ = nowSeconds;
    } else if (nowSeconds - calmSince_ >= kCalmSeconds) {
        level_ = better;
        calmSince_ = -1.0;
    }
    return level_;
}

} // namespace cutpro::core
