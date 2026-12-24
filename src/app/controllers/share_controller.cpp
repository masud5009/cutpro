#include "controllers/share_controller.h"

#include <QFileInfo>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>
#include <array>
#include <utility>

namespace cutpro::app {

namespace {

struct Platform {
    const char* id;
    const char* name;
    const char* page;
    bool takesPaste; // A file can be pasted into the page
};

constexpr std::array kPlatforms{
    Platform{"youtube", "YouTube", "https://www.youtube.com/upload", false},
    Platform{"tiktok", "TikTok", "https://www.tiktok.com/upload", false},
    Platform{"instagram", "Instagram", "https://www.instagram.com/", false},
    Platform{"facebook", "Facebook", "https://www.facebook.com/", false},
    Platform{"x", "X", "https://x.com/compose/post", true},
    Platform{"whatsapp", "WhatsApp", "https://web.whatsapp.com/", true},
};

} // namespace

ShareController::ShareController(std::unique_ptr<SystemShare> system, QObject* parent)
    : QObject(parent), system_(std::move(system)) {}

QVariantList ShareController::platforms() const {
    QVariantList list;
    for (const Platform& p : kPlatforms) {
        list.push_back(QVariantMap{{QStringLiteral("id"), QString::fromLatin1(p.id)}, {QStringLiteral("name"), QString::fromLatin1(p.name)}});
    }
    return list;
}

bool ShareController::say(const QString& text) {
    if (message_ != text) {
        message_ = text;
        Q_EMIT messageChanged();
    }
    return true;
}

bool ShareController::isThere(const QString& filePath) {
    if (!filePath.isEmpty() && QFileInfo(filePath).isFile()) {
        return true;
    }
    say(QStringLiteral("The file is no longer there. Export it again."));
    return false;
}

bool ShareController::share(const QString& filePath) {
    if (!isThere(filePath)) return false;
    if (!system_->share(filePath, QFileInfo(filePath).completeBaseName())) {
        say(QStringLiteral("The share window did not open. Use one of the pages, or copy the file."));
        return false;
    }
    return say({});
}

bool ShareController::showInFolder(const QString& filePath) {
    if (!isThere(filePath)) return false;
    if (!system_->showInFolder(filePath)) {
        say(QStringLiteral("The folder did not open."));
        return false;
    }
    return say({});
}

bool ShareController::copyFile(const QString& filePath) {
    if (!isThere(filePath) || !system_->copyFile(filePath)) return false;
    return say(QStringLiteral("File copied. Paste it into a chat, an email or a folder."));
}

bool ShareController::openPlatform(const QString& id, const QString& filePath) {
    const auto it = std::find_if(kPlatforms.begin(), kPlatforms.end(), [&](const Platform& p) { return id == QLatin1String(p.id); });
    if (it == kPlatforms.end() || !isThere(filePath)) return false;
    const QString name = QString::fromLatin1(it->name);
    if (!system_->openPage(QUrl(QString::fromLatin1(it->page)))) {
        say(QStringLiteral("No browser opened for %1.").arg(name));
        return false;
    }
    (void)system_->copyFile(filePath);
    if (it->takesPaste) {
        return say(QStringLiteral("%1 is open in your browser. Paste the file there.").arg(name));
    }
    (void)system_->showInFolder(filePath);
    return say(QStringLiteral("%1 is open in your browser. Drag the selected file into the page.").arg(name));
}

} // namespace cutpro::app
