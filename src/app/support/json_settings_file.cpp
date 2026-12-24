#include "support/json_settings_file.h"

#include <QFile>
#include <QJsonDocument>
#include <QMetaObject>
#include <QSaveFile>

#include <utility>

namespace cutpro::app {

namespace {

[[nodiscard]] QString toQString(const std::filesystem::path& p) {
    return QString::fromStdU16String(p.u16string());
}

} // namespace

JsonSettingsFile::JsonSettingsFile(std::filesystem::path file, QObject* parent)
    : QObject(parent), file_(std::move(file)) {
    worker_.setMaxThreadCount(1);
}

JsonSettingsFile::~JsonSettingsFile() {
    finish();
}

void JsonSettingsFile::load(std::function<void(const QJsonObject&)> done) {
    worker_.start([this, done = std::move(done)] {
        QJsonObject content;
        QFile in(toQString(file_));
        if (in.size() <= kMaxBytes && in.open(QIODevice::ReadOnly)) {
            content = QJsonDocument::fromJson(in.read(kMaxBytes)).object();
        }
        QMetaObject::invokeMethod(this, [done, content] { done(content); }, Qt::QueuedConnection);
    });
}

void JsonSettingsFile::save(const QJsonObject& content) {
    worker_.start([this, content] {
        std::error_code ec;
        std::filesystem::create_directories(file_.parent_path(), ec);
        QSaveFile out(toQString(file_));
        if (out.open(QIODevice::WriteOnly)) {
            out.write(QJsonDocument(content).toJson());
            out.commit();
        }
    });
}

void JsonSettingsFile::finish() {
    worker_.waitForDone();
}

} // namespace cutpro::app
