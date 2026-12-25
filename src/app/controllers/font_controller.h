#pragma once

#include "controllers/project_controller.h"

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QUrl>

#include <filesystem>

namespace cutpro::app {

// Font list for the text tools: fonts installed on this computer plus `.ttf` / `.otf` / `.ttc` files
// the user imported. Imported files are copied to `<appData>/fonts` and loaded at every start.
// Projects and presets only ever store the family name.
class FontController : public QObject {
    Q_OBJECT

    Q_PROPERTY(QStringList families READ families NOTIFY familiesChanged) // Imported ones first
    Q_PROPERTY(QStringList customFamilies READ customFamilies NOTIFY familiesChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    explicit FontController(ProjectController& projectController, QObject* parent = nullptr);
    ~FontController() override;

    [[nodiscard]] QStringList families() const { return families_; }
    [[nodiscard]] QStringList customFamilies() const { return customFiles_.keys(); }
    [[nodiscard]] bool busy() const noexcept { return pendingJobs_ > 0; }
    [[nodiscard]] QString statusText() const { return statusText_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }
    [[nodiscard]] std::filesystem::path fontsDirectory() const;

    Q_INVOKABLE bool importFontUrls(const QList<QUrl>& fileUrls);
    // Removes an imported font from the library. It stays usable until the app is closed.
    Q_INVOKABLE bool removeFont(const QString& family);
    Q_INVOKABLE bool isAvailable(const QString& family) const;
    Q_INVOKABLE void clearStatus();
    // The imported file that has the family, or empty for fonts of this computer
    [[nodiscard]] std::filesystem::path fileOf(const QString& family) const;
    // Imports the fonts that came with a project, without a message
    void addFromFolder(const std::filesystem::path& folder);

    void shutdown();

Q_SIGNALS:
    void familiesChanged();
    void statusChanged();
    void fontImported(const QString& family);

private:
    void loadLibrary();
    // Registers the bytes on this (GUI) thread; `libraryFile` is empty for a new import.
    void registerFont(const QByteArray& bytes, const QString& sourceName, const QString& libraryFile, bool quiet = false);
    void rebuildFamilies();
    void setStatus(const QString& text, bool isError);
    void jobStarted();
    void jobFinished();

    ProjectController& projectController_;
    QStringList families_;
    QMap<QString, QString> customFiles_; // Family -> file name inside `fontsDirectory()`
    QString statusText_;
    bool statusIsError_ = false;
    int pendingJobs_ = 0;
    QThreadPool worker_; // Single thread
};

} // namespace cutpro::app
