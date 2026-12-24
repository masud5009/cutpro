#pragma once

#include <cstdint>
#include <memory>

namespace cutpro::render {

// How much graphics memory this program uses, the part shared with the processor included.
class GpuMemoryMeter {
public:
    virtual ~GpuMemoryMeter() = default;
    // 0 when the system does not tell
    [[nodiscard]] virtual std::uint64_t usedBytes() = 0;
};

[[nodiscard]] std::unique_ptr<GpuMemoryMeter> createGpuMemoryMeter();

} // namespace cutpro::render
