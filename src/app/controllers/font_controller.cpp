#include "controllers/font_controller.h"

#include <cutpro/render/passes/font_registry.h>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QMetaObject>
#include <QSaveFile>

#include <algorithm>
#include <span>
#include <utility>

namespace cutpro::app {

namespace {

[[nodiscard]] QString toQString(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

// Empty when the file cannot be read or is larger than a font may be.
[[nodiscard]] QByteArray readFontFile(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) ||
        f.size() > static_cast<qint64>(render::FontRegistry::kMaxFontFileBytes)) {
        return {};
    }
    return f.readAll();
}

} // namespace

FontController::FontController(ProjectController& projectController, QObject* parent)
    : QObject(parent), projectController_(projectController) {
    worker_.setMaxThreadCount(1);
    rebuildFamilies();
    loadLibrary();
}

FontController::~FontController() {
    shutdown();
}

void FontController::shutdown() {
    worker_.waitForDone();
}

std::filesystem::path FontController::fontsDirectory() const {
    return projectController_.appDataRoot() / "fonts";
}

void FontController::jobStarted() {
    ++pendingJobs_;
    Q_EMIT statusChanged();
}

void FontController::jobFinished() {
    --pendingJobs_;
    Q_EMIT statusChanged();
}

void FontController::loadLibrary() {
    jobStarted();
    worker_.start([this, dir = QDir(toQString(fontsDirectory()))] {
        const QStringList files = dir.entryList(
            {QStringLiteral("*.ttf"), QStringLiteral("*.otf"), QStringLiteral("*.ttc")},
            QDir::Files,
            QDir::Name);
        for (const QString& name : files) {
            const QByteArray bytes = readFontFile(dir.filePath(name));
            if (!bytes.isEmpty()) {
                QMetaObject::invokeMethod(
                    this,
                    [this, bytes, name] { registerFont(bytes, name, name); },
                    Qt::QueuedConnection);
            }
        }
        QMetaObject::invokeMethod(this, [this] { jobFinished(); }, Qt::QueuedConnection);
    });
}

bool FontController::importFontUrls(const QList<QUrl>& fileUrls) {
    bool started = false;
    for (const QUrl& url : fileUrls) {
        const QString path = url.toLocalFile();
        if (path.isEmpty()) {
            continue;
        }
        started = true;
        jobStarted();
        worker_.start([this, path] {
            const QByteArray bytes = readFontFile(path);
            QMetaObject::invokeMethod(
                this,
                [this, bytes, name = QFileInfo(path).fileName()] {
                    if (bytes.isEmpty()) {
                        setStatus(QStringLiteral("Could not read %1 (48 MB at most)").arg(name), true);
                    } else {
                        registerFont(bytes, name, QString());
                    }
                    jobFinished();
                },
                Qt::QueuedConnection);
        });
    }
    return started;
}

void FontController::registerFont(const QByteArray& bytes,
                                  const QString& sourceName,
                                  const QString& libraryFile,
                                  bool quiet) {
    const auto families = render::FontRegistry::registerFont(
        std::span(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                  static_cast<std::size_t>(bytes.size())));
    if (!families) {
        if (quiet) return;
        setStatus(QStringLiteral("%1: %2").arg(
                      sourceName, QString::fromStdString(families.error().message)),
                  true);
        return;
    }

    QString fileName = libraryFile;
    if (fileName.isEmpty()) {
        // The content hash makes a second import of the same file land on the same name
        const QFileInfo info(sourceName);
        const QString hash = QString::fromLatin1(
            QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().left(12));
        fileName = QStringLiteral("%1-%2.%3").arg(
            info.completeBaseName(), hash, info.suffix().toLower());
        jobStarted();
        worker_.start([this, bytes, dir = QDir(toQString(fontsDirectory())), fileName] {
            bool ok = QFile::exists(dir.filePath(fileName));
            if (!ok && dir.mkpath(QStringLiteral("."))) {
                QSaveFile out(dir.filePath(fileName));
                ok = out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size() && out.commit();
            }
            QMetaObject::invokeMethod(
                this,
                [this, ok, fileName] {
                    if (!ok) {
                        setStatus(QStringLiteral("Could not store %1; it is available until you close CutPro")
                                      .arg(fileName),
                                  true);
                    }
                    jobFinished();
                },
                Qt::QueuedConnection);
        });
    }
    for (const std::string& family : families.value()) {
        customFiles_.insert(QString::fromStdString(family), fileName);
    }
    rebuildFamilies();
    if (libraryFile.isEmpty() && !quiet) {
        const QString first = QString::fromStdString(families->front());
        setStatus(QStringLiteral("Added font \"%1\"").arg(first), false);
        Q_EMIT fontImported(first);
    }
}

std::filesystem::path FontController::fileOf(const QString& family) const {
    const QString name = customFiles_.value(family);
    return name.isEmpty() ? std::filesystem::path{} : fontsDirectory() / name.toStdU16String();
}

void FontController::addFromFolder(const std::filesystem::path& folder) {
    static constexpr qsizetype kMaxFiles = 64;
    jobStarted();
    worker_.start([this, dir = QDir(toQString(folder))] {
        const QStringList files = dir.entryList(
            {QStringLiteral("*.ttf"), QStringLiteral("*.otf"), QStringLiteral("*.ttc")}, QDir::Files, QDir::Name);
        for (const QString& name : files.first(std::min(files.size(), kMaxFiles))) {
            const QByteArray bytes = readFontFile(dir.filePath(name));
            if (!bytes.isEmpty()) {
                QMetaObject::invokeMethod(
                    this, [this, bytes, name] { registerFont(bytes, name, QString(), true); }, Qt::QueuedConnection);
            }
        }
        QMetaObject::invokeMethod(this, [this] { jobFinished(); }, Qt::QueuedConnection);
    });
}

bool FontController::removeFont(const QString& family) {
    const QString fileName = customFiles_.value(family);
    if (fileName.isEmpty()) {
        return false;
    }
    customFiles_.removeIf([&fileName](const auto& it) { return it.value() == fileName; });
    rebuildFamilies();
    jobStarted();
    worker_.start([this, path = QDir(toQString(fontsDirectory())).filePath(fileName), family] {
        const bool ok = QFile::remove(path) || !QFile::exists(path);
        QMetaObject::invokeMethod(
            this,
            [this, ok, family] {
                setStatus(ok ? QStringLiteral("Removed font \"%1\"").arg(family)
                             : QStringLiteral("Could not remove font \"%1\"").arg(family),
                          !ok);
                jobFinished();
            },
            Qt::QueuedConnection);
    });
    return true;
}

bool FontController::isAvailable(const QString& family) const {
    return customFiles_.contains(family) ||
           render::FontRegistry::isFamilyAvailable(family.toStdString());
}

void FontController::rebuildFamilies() {
    QStringList list = customFiles_.keys();
    for (const QString& family : QFontDatabase::families()) {
        // "@..." are rotated variants for vertical East Asian text
        if (!family.startsWith(QLatin1Char('@')) && !QFontDatabase::isPrivateFamily(family) &&
            !customFiles_.contains(family)) {
            list.push_back(family);
        }
    }
    families_ = std::move(list);
    Q_EMIT familiesChanged();
}

void FontController::clearStatus() {
    setStatus(QString(), false);
}

void FontController::setStatus(const QString& text, bool isError) {
    if (statusText_ != text || statusIsError_ != isError) {
        statusText_ = text;
        statusIsError_ = isError;
        Q_EMIT statusChanged();
    }
}

} // namespace cutpro::app
