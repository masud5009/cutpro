#include <cutpro/render/rhi/rhi_context.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QString>
#include <QtGui/QGuiApplication>

#include <memory>
#include <mutex>

// Must live at global namespace scope for Qt's Q_INIT_RESOURCE macro on static libraries.
static void cutproInitShaderResourceOnce() {
    Q_INIT_RESOURCE(cutpro_render_shaders);
}

namespace cutpro::render {

void ensureRenderShadersRegistered() {
    static std::once_flag sOnce;
    std::call_once(sOnce, []() { cutproInitShaderResourceOnce(); });
}

void ensureGuiPlatformInitialized() {
    if (QGuiApplication::instance() != nullptr || QCoreApplication::instance() != nullptr) {
        return;
    }
    static int sArgc = 1;
    static char sArg0[] = "cutpro_headless";
    static char* sArgv[] = {sArg0, nullptr};
    static auto sHeadlessApp = std::make_unique<QGuiApplication>(sArgc, sArgv);
    (void)sHeadlessApp;
}

core::Result<QShader> loadEmbeddedShader(std::string_view resourcePath) {
    ensureRenderShadersRegistered();

    const QString qpath =
        QString::fromUtf8(resourcePath.data(), static_cast<qsizetype>(resourcePath.size()));
    QFile f(qpath);
    if (!f.open(QIODevice::ReadOnly)) {
        return core::Err(core::ErrorCode::IoError,
                         "Failed to open embedded shader resource: " + std::string(resourcePath));
    }

    const QByteArray bytes = f.readAll();
    QShader shader = QShader::fromSerialized(bytes);
    if (!shader.isValid()) {
        return core::Err(core::ErrorCode::ParseError,
                         "Invalid serialized QShader in resource: " + std::string(resourcePath));
    }
    return shader;
}

RhiContext::RhiContext(QRhi* rhi, bool ownsRhi) noexcept : rhi_(rhi), ownsRhi_(ownsRhi) {}

RhiContext::~RhiContext() {
    if (ownsRhi_ && rhi_ != nullptr) {
        delete rhi_;
        rhi_ = nullptr;
    }
}

core::Result<std::unique_ptr<RhiContext>> RhiContext::createOffscreen(
    const RhiInitOptions& options) {
    ensureRenderShadersRegistered();

    RhiBackendPreference pref = options.backend;
    if (pref == RhiBackendPreference::PlatformDefault) {
#if defined(_WIN32)
        pref = RhiBackendPreference::D3D11;
#elif defined(__APPLE__)
        pref = RhiBackendPreference::Metal;
#else
        pref = RhiBackendPreference::Vulkan;
#endif
    }

    QRhi::Flags flags{};
    if (options.preferSoftwareAdapter) {
        flags |= QRhi::PreferSoftwareRenderer;
    }

    QRhi* created = nullptr;
    switch (pref) {
#if defined(_WIN32)
        case RhiBackendPreference::D3D11: {
            QRhiD3D11InitParams params;
            params.enableDebugLayer = options.enableDebugLayer;
            created = QRhi::create(QRhi::D3D11, &params, flags);
            break;
        }
        case RhiBackendPreference::D3D12: {
            QRhiD3D12InitParams params;
            params.enableDebugLayer = options.enableDebugLayer;
            created = QRhi::create(QRhi::D3D12, &params, flags);
            break;
        }
#endif
#if defined(__APPLE__)
        case RhiBackendPreference::Metal: {
            QRhiMetalInitParams params;
            created = QRhi::create(QRhi::Metal, &params, flags);
            break;
        }
#endif
        case RhiBackendPreference::Null: {
            QRhiNullInitParams params;
            created = QRhi::create(QRhi::Null, &params, flags);
            break;
        }
        default:
            return core::Err(core::ErrorCode::InvalidArgument,
                             "Requested RHI backend is not enabled on this platform");
    }

    if (created == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to create headless QRhi device");
    }

    return std::unique_ptr<RhiContext>(new RhiContext(created, /*ownsRhi=*/true));
}

core::Result<std::unique_ptr<RhiContext>> RhiContext::fromExternalRhi(QRhi* externalRhi) {
    if (externalRhi == nullptr) {
        return core::Err(core::ErrorCode::InvalidArgument, "External QRhi pointer is null");
    }
    ensureRenderShadersRegistered();
    return std::unique_ptr<RhiContext>(new RhiContext(externalRhi, /*ownsRhi=*/false));
}

std::string RhiContext::backendName() const {
    if (rhi_ == nullptr || rhi_->backendName() == nullptr) {
        return "None";
    }
    return std::string(rhi_->backendName());
}

std::string RhiContext::driverName() const {
    if (rhi_ == nullptr) {
        return {};
    }
    const QByteArray dev = rhi_->driverInfo().deviceName;
    return std::string(dev.constData(), static_cast<std::size_t>(dev.size()));
}

QRhiDriverInfo::DeviceType RhiContext::deviceType() const {
    return (rhi_ != nullptr) ? rhi_->driverInfo().deviceType : QRhiDriverInfo::UnknownDevice;
}

bool RhiContext::isFormatSupported(QRhiTexture::Format format, QRhiTexture::Flags flags) const {
    return (rhi_ != nullptr) && rhi_->isTextureFormatSupported(format, flags);
}

bool RhiContext::isP010TextureSupported() const {
    return isFormatSupported(QRhiTexture::R16) && isFormatSupported(QRhiTexture::RG16);
}

} // namespace cutpro::render
