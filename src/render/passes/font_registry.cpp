#include <cutpro/render/passes/font_registry.h>

#include <cutpro/render/passes/text_rasterizer.h>
#include <cutpro/render/rhi/rhi_context.h>

#include <QtCore/QByteArray>
#include <QtCore/QCryptographicHash>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtGui/QFontDatabase>

#include <atomic>
#include <map>
#include <mutex>

namespace cutpro::render {

namespace {

struct Registry {
    std::mutex mutex;
    std::map<QByteArray, std::vector<std::string>> familiesByHash; // Bounded by kMaxTotalFontBytes
    std::size_t totalBytes = 0;
    std::atomic<int> generation{0};
};

[[nodiscard]] Registry& registry() {
    static Registry sRegistry;
    return sRegistry;
}

[[nodiscard]] bool hasFontSignature(std::span<const std::uint8_t> data) noexcept {
    if (data.size() < 12) {
        return false;
    }
    const std::uint32_t tag = (static_cast<std::uint32_t>(data[0]) << 24U) |
                              (static_cast<std::uint32_t>(data[1]) << 16U) |
                              (static_cast<std::uint32_t>(data[2]) << 8U) |
                              static_cast<std::uint32_t>(data[3]);
    return tag == 0x00010000U || // TrueType
           tag == 0x4F54544FU || // 'OTTO'
           tag == 0x74746366U || // 'ttcf'
           tag == 0x74727565U;   // 'true'
}

} // namespace

core::Result<std::vector<std::string>> FontRegistry::registerFont(
    std::span<const std::uint8_t> fontFile) {
    if (!hasFontSignature(fontFile)) {
        return core::Err(core::ErrorCode::ParseError, "Not a TrueType or OpenType font file");
    }
    if (fontFile.size() > kMaxFontFileBytes) {
        return core::Err(core::ErrorCode::OutOfRange, "Font file is larger than 48 MB");
    }
    ensureGuiPlatformInitialized();

    const QByteArray bytes(reinterpret_cast<const char*>(fontFile.data()),
                           static_cast<qsizetype>(fontFile.size()));
    const QByteArray hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);

    Registry& reg = registry();
    std::vector<std::string> families;
    {
        std::scoped_lock lock(reg.mutex);
        if (const auto it = reg.familiesByHash.find(hash); it != reg.familiesByHash.end()) {
            return it->second;
        }
        if (reg.totalBytes + fontFile.size() > kMaxTotalFontBytes) {
            return core::Err(core::ErrorCode::OutOfRange,
                             "Custom fonts are limited to 128 MB in total");
        }
        const int id = QFontDatabase::addApplicationFontFromData(bytes);
        const QStringList names =
            id >= 0 ? QFontDatabase::applicationFontFamilies(id) : QStringList{};
        if (names.isEmpty()) {
            return core::Err(core::ErrorCode::ParseError, "The font file is damaged or unsupported");
        }
        for (const QString& name : names) {
            families.push_back(name.toStdString());
        }
        reg.familiesByHash.emplace(hash, families);
        reg.totalBytes += fontFile.size();
        reg.generation.fetch_add(1, std::memory_order_release);
    }
    // Titles already drawn with a fallback font must be drawn again
    sharedTextRasterizer().clear();
    return families;
}

bool FontRegistry::isFamilyAvailable(const std::string& family) {
    ensureGuiPlatformInitialized();
    return QFontDatabase::hasFamily(QString::fromStdString(family));
}

std::size_t FontRegistry::totalBytes() {
    std::scoped_lock lock(registry().mutex);
    return registry().totalBytes;
}

int FontRegistry::generation() noexcept {
    return registry().generation.load(std::memory_order_acquire);
}

} // namespace cutpro::render
