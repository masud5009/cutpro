#include <cutpro/render/rhi/gpu_memory.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <dxgi1_4.h>
#include <wrl/client.h>

#include <vector>

namespace cutpro::render {

namespace {

class DxgiMemoryMeter final : public GpuMemoryMeter {
public:
    DxgiMemoryMeter() {
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
            return;
        }
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) == S_OK; ++i) {
            Microsoft::WRL::ComPtr<IDXGIAdapter3> withMemory;
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(adapter.As(&withMemory)) && SUCCEEDED(adapter->GetDesc1(&desc)) &&
                (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
                adapters_.push_back(std::move(withMemory));
            }
            adapter.Reset();
        }
    }

    std::uint64_t usedBytes() override {
        std::uint64_t sum = 0;
        for (const auto& adapter : adapters_) {
            for (const auto group : {DXGI_MEMORY_SEGMENT_GROUP_LOCAL, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL}) {
                DXGI_QUERY_VIDEO_MEMORY_INFO info{};
                if (SUCCEEDED(adapter->QueryVideoMemoryInfo(0, group, &info))) {
                    sum += info.CurrentUsage;
                }
            }
        }
        return sum;
    }

private:
    std::vector<Microsoft::WRL::ComPtr<IDXGIAdapter3>> adapters_;
};

} // namespace

std::unique_ptr<GpuMemoryMeter> createGpuMemoryMeter() {
    return std::make_unique<DxgiMemoryMeter>();
}

} // namespace cutpro::render
