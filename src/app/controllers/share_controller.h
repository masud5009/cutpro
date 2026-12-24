#pragma once

#include "platform/system_share.h"

#include <QObject>
#include <QString>
#include <QVariantList>

#include <memory>

namespace cutpro::app {

// Passes finished files on: to the apps of the computer, or to the upload page of a platform. The
// user signs in and posts there; CutPro sends nothing by itself and never sees an account.
class ShareController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool canShare READ canShare CONSTANT)
    Q_PROPERTY(QVariantList platforms READ platforms CONSTANT)
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)

public:
    explicit ShareController(std::unique_ptr<SystemShare> system = createSystemShare(), QObject* parent = nullptr);

    [[nodiscard]] bool canShare() const { return system_->canShare(); }
    [[nodiscard]] QVariantList platforms() const;
    [[nodiscard]] const QString& message() const noexcept { return message_; }

    Q_INVOKABLE bool share(const QString& filePath);
    Q_INVOKABLE bool showInFolder(const QString& filePath);
    Q_INVOKABLE bool copyFile(const QString& filePath);
    // Opens the upload page, shows the file next to it and puts it on the clipboard.
    Q_INVOKABLE bool openPlatform(const QString& id, const QString& filePath);
    Q_INVOKABLE void clearMessage() { say({}); }

Q_SIGNALS:
    void messageChanged();

private:
    bool say(const QString& text);
    [[nodiscard]] bool isThere(const QString& filePath);

    std::unique_ptr<SystemShare> system_;
    QString message_;
};

} // namespace cutpro::app
