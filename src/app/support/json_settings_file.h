#pragma once

#include <QJsonObject>
#include <QObject>
#include <QThreadPool>

#include <filesystem>
#include <functional>

namespace cutpro::app {

// A small settings file of the app. It is read and written on a thread of its own, one step after
// another, and every write replaces the file as a whole.
class JsonSettingsFile : public QObject {
public:
    explicit JsonSettingsFile(std::filesystem::path file, QObject* parent = nullptr);
    ~JsonSettingsFile() override;

    // `done` runs on the UI thread. The object is empty when there is no file yet, or a broken one.
    void load(std::function<void(const QJsonObject&)> done);
    void save(const QJsonObject& content);
    // Waits for the last write.
    void finish();

private:
    static constexpr qint64 kMaxBytes = 1024 * 1024;

    std::filesystem::path file_;
    QThreadPool worker_;
};

} // namespace cutpro::app
