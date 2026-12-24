#pragma once

#include <cutpro/core/jobs/memory_budget_manager.h>

#include <cstdint>

namespace cutpro::core {

struct MemoryReading {
    std::uint64_t totalBytes = 0;     // Of the computer
    std::uint64_t availableBytes = 0; // Free for any program
    std::uint64_t ownBytes = 0;       // Used by this program, graphics memory included
};

// What the operating system says now. Quick, and safe on any thread. Graphics memory is not in it.
[[nodiscard]] MemoryReading readSystemMemory() noexcept;

enum class MemoryLevel : std::uint8_t {
    Normal = 0,
    Tight = 1,    // Other programs need memory, or this one nears its limit
    Critical = 2,
};

// Follows the readings. Memory is given back at once, and only taken again when there was enough
// of it for a while.
class MemoryGovernor {
public:
    static constexpr double kCalmSeconds = 10.0;

    explicit MemoryGovernor(const MemoryBudgets& budgets) : budgets_(budgets) {}

    MemoryLevel update(const MemoryReading& reading, double nowSeconds) noexcept;
    [[nodiscard]] MemoryLevel level() const noexcept { return level_; }
    // The budgets for the present level
    [[nodiscard]] MemoryBudgets budgets() const noexcept { return budgetsFor(level_); }
    [[nodiscard]] MemoryBudgets budgetsFor(MemoryLevel level) const noexcept;

private:
    [[nodiscard]] MemoryLevel levelOf(const MemoryReading& reading) const noexcept;

    MemoryBudgets budgets_;
    MemoryLevel level_ = MemoryLevel::Normal;
    double calmSince_ = -1.0;
};

} // namespace cutpro::core
