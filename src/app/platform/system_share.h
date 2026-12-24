#pragma once

#include <QString>
#include <QUrl>

#include <memory>

namespace cutpro::app {

// What the operating system offers for a finished file.
class SystemShare {
public:
    virtual ~SystemShare() = default;
    // The system's own share window with the apps and people of the user
    [[nodiscard]] virtual bool canShare() const = 0;
    virtual bool share(const QString& filePath, const QString& title) = 0;
    virtual bool showInFolder(const QString& filePath) = 0;
    virtual bool openPage(const QUrl& url) = 0;
    // As a file, ready to be pasted into a chat or a folder
    virtual bool copyFile(const QString& filePath) = 0;
};

[[nodiscard]] std::unique_ptr<SystemShare> createSystemShare();

} // namespace cutpro::app
