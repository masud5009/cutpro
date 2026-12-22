#include <cutpro/render/rhi_info.h>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4127)
#endif
#include <rhi/qrhi.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace cutpro::render {

std::string_view preferredRhiBackendName() noexcept {
#if defined(_WIN32)
    constexpr QRhi::Implementation impl = QRhi::D3D11;
#elif defined(__APPLE__)
    constexpr QRhi::Implementation impl = QRhi::Metal;
#else
    constexpr QRhi::Implementation impl = QRhi::Vulkan;
#endif

    switch (impl) {
        case QRhi::D3D11:
            return "D3D11";
        case QRhi::D3D12:
            return "D3D12";
        case QRhi::Vulkan:
            return "Vulkan";
        case QRhi::Metal:
            return "Metal";
        case QRhi::OpenGLES2:
            return "OpenGL";
        case QRhi::Null:
            return "Null";
    }
    return "Unknown";
}

} // namespace cutpro::render
