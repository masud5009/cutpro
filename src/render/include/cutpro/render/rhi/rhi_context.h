#pragma once

#include <cutpro/core/result.h>
#include <cutpro/render/rhi/rhi_headers.h>

#include <memory>
#include <string>
#include <string_view>

namespace cutpro::render {

enum class RhiBackendPreference : std::uint8_t {
    PlatformDefault = 0, // Windows: D3D11, macOS: Metal, Linux: Vulkan
    D3D11 = 1,
    D3D12 = 2,
    Vulkan = 3,
    Metal = 4,
    OpenGL = 5,
    Null = 6,
};

struct RhiInitOptions {
    RhiBackendPreference backend = RhiBackendPreference::PlatformDefault;
    bool enableDebugLayer = false;
    bool preferSoftwareAdapter = false;
};

// Ensures embedded `.qsb` shader resources inside static `cutpro_render` are registered.
void ensureRenderShadersRegistered();

// Ensures a headless-compatible `QGuiApplication` exists so DirectWrite/HarfBuzz font shaping
// (`QTextLayout`) and `QImageReader` plugins work inside headless unit tests and CLI exports.
void ensureGuiPlatformInitialized();

// Loads a precompiled `.qsb` shader bundle from Qt resources (e.g. ":/cutpro/shaders/compositor.vert.qsb").
[[nodiscard]] core::Result<QShader> loadEmbeddedShader(std::string_view resourcePath);

// Owns a headless offscreen `QRhi` device OR wraps an externally owned `QRhi*`
// (such as `QQuickRhiItem::rhi()` in Step 1.9 so UI preview shares the window GPU device).
class RhiContext {
public:
    ~RhiContext();

    RhiContext(const RhiContext&) = delete;
    RhiContext& operator=(const RhiContext&) = delete;

    // Creates an owned headless offscreen QRhi instance (no QWindow/QOffscreenSurface needed on D3D11).
    [[nodiscard]] static core::Result<std::unique_ptr<RhiContext>> createOffscreen(
        const RhiInitOptions& options = {});

    // Wraps a non-owned external QRhi* (e.g. from Qt Quick's scene graph).
    [[nodiscard]] static core::Result<std::unique_ptr<RhiContext>> fromExternalRhi(
        QRhi* externalRhi);

    [[nodiscard]] QRhi* rhi() const noexcept { return rhi_; }
    [[nodiscard]] bool ownsRhi() const noexcept { return ownsRhi_; }

    [[nodiscard]] std::string backendName() const;
    [[nodiscard]] std::string driverName() const;
    [[nodiscard]] QRhiDriverInfo::DeviceType deviceType() const;

    [[nodiscard]] bool isFormatSupported(QRhiTexture::Format format,
                                         QRhiTexture::Flags flags = {}) const;
    [[nodiscard]] bool isP010TextureSupported() const;

private:
    RhiContext(QRhi* rhi, bool ownsRhi) noexcept;

    QRhi* rhi_ = nullptr;
    bool ownsRhi_ = false;
};

} // namespace cutpro::render
