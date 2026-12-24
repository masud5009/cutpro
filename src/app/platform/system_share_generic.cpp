#include "platform/system_share.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMimeData>

namespace cutpro::app {

namespace {

class GenericShare final : public SystemShare {
public:
    [[nodiscard]] bool canShare() const override { return false; }
    bool share(const QString&, const QString&) override { return false; }
    bool showInFolder(const QString& filePath) override {
        return QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(filePath).absolutePath()));
    }
    bool openPage(const QUrl& url) override { return QDesktopServices::openUrl(url); }
    bool copyFile(const QString& filePath) override {
        auto* data = new QMimeData;
        data->setUrls({QUrl::fromLocalFile(filePath)});
        QGuiApplication::clipboard()->setMimeData(data); // Takes `data`
        return true;
    }
};

} // namespace

std::unique_ptr<SystemShare> createSystemShare() {
    return std::make_unique<GenericShare>();
}

} // namespace cutpro::app
