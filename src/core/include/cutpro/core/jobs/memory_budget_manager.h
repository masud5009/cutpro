#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>

namespace cutpro::core {

enum class MemoryProfile : std::uint8_t {
    Low8GB = 0,
    Standard16GBPlus = 1,
    Custom = 2,
};

struct MemoryBudgets {
    MemoryProfile profile = MemoryProfile::Low8GB;
    std::uint64_t detectedSystemRamBytes = 0;
    std::size_t frameCacheMaxBytes = 256ULL * 1024ULL * 1024ULL;
    std::size_t gpuTexturePoolMaxBytes = 192ULL * 1024ULL * 1024ULL;
    std::size_t thumbnailCacheMaxBytes = 64ULL * 1024ULL * 1024ULL;
    std::size_t waveformAndAudioCacheMaxBytes = 64ULL * 1024ULL * 1024ULL;
    std::size_t workingSetCeilingBytes = 1536ULL * 1024ULL * 1024ULL;

    [[nodiscard]] constexpr std::size_t combinedThumbAndWaveformMaxBytes() const noexcept {
        return thumbnailCacheMaxBytes + waveformAndAudioCacheMaxBytes;
    }

    [[nodiscard]] friend bool operator==(const MemoryBudgets&,
                                         const MemoryBudgets&) noexcept = default;
};

class MemoryBudgetManager {
public:
    static constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
    static constexpr std::uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;

    explicit MemoryBudgetManager(std::optional<std::uint64_t> systemRamBytesOverride = std::nullopt);

    [[nodiscard]] static std::uint64_t detectTotalSystemMemoryBytes() noexcept;
    [[nodiscard]] static MemoryBudgets computeBudgetsForSystemRam(
        std::uint64_t totalRamBytes) noexcept;

    [[nodiscard]] MemoryBudgets currentBudgets() const;

    void setCustomBudgets(MemoryBudgets customBudgets);
    void resetToAutoDetected(std::optional<std::uint64_t> systemRamBytesOverride = std::nullopt);

private:
    mutable std::mutex mutex_;
    MemoryBudgets budgets_;
};

} // namespace cutpro::core
