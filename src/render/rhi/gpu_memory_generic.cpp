#include <cutpro/render/rhi/gpu_memory.h>

namespace cutpro::render {

namespace {

class NoMeter final : public GpuMemoryMeter {
public:
    std::uint64_t usedBytes() override { return 0; }
};

} // namespace

std::unique_ptr<GpuMemoryMeter> createGpuMemoryMeter() {
    return std::make_unique<NoMeter>();
}

} // namespace cutpro::render
