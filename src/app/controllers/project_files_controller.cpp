#include "controllers/project_files_controller.h"

#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/media/probe/media_prober.h>

#include <QDateTime>
#include <QDir>
#include <QGuiApplication>
#include <QMetaObject>
#include <QProcessEnvironment>
#include <QVariantMap>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <system_error>
#include <thread>
#include <utility>

namespace cutpro::app {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kMaxSearchedFiles = 300'000;
constexpr int kMaxSearchDepth = 24;
constexpr std::size_t kMaxCandidates = 12; // With the same name

[[nodiscard]] QString toQString(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()), static_cast<qsizetype>(u8.size()));
}

[[nodiscard]] fs::path toPath(const QUrl& url) {
    fs::path path(url.toLocalFile().toStdU16String());
    return path.make_preferred();
}

[[nodiscard]] QString kindText(core::ProjectFileKind kind) {
    switch (kind) {
        case core::ProjectFileKind::Lut: return QStringLiteral("Color look (LUT)");
        case core::ProjectFileKind::Sticker: return QStringLiteral("Sticker");
        case core::ProjectFileKind::TransitionShape: return QStringLiteral("Transition shape");
        case core::ProjectFileKind::Picture: return QStringLiteral("Background picture");
        case core::ProjectFileKind::Cutout: return QStringLiteral("Removed background (can be made again)");
        case core::ProjectFileKind::Model: return QStringLiteral("AI model");
        case core::ProjectFileKind::Media: break;
    }
    return QStringLiteral("Media");
}

[[nodiscard]] QString sizeText(std::uint64_t bytes) {
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    if (mb < 0.1) return QStringLiteral("less than 0.1 MB");
    return mb < 1000.0 ? QStringLiteral("%1 MB").arg(mb, 0, 'f', mb < 10.0 ? 1 : 0)
                       : QStringLiteral("%1 GB").arg(mb / 1024.0, 0, 'f', 1);
}

[[nodiscard]] QString filesText(std::size_t n) {
    return n == 1 ? QStringLiteral("1 file") : QStringLiteral("%1 files").arg(n);
}

[[nodiscard]] QString lowerName(const fs::path& path) {
    return toQString(path.filename()).toLower();
}

// How many folders above the file have the same name, from the file up
[[nodiscard]] int sameFolders(const fs::path& a, const fs::path& b) {
    int same = 0;
    fs::path x = a.parent_path();
    fs::path y = b.parent_path();
    while (x.has_filename() && y.has_filename() && lowerName(x) == lowerName(y)) {
        ++same;
        x = x.parent_path();
        y = y.parent_path();
    }
    return same;
}

enum class Match { Same, Usable, TooShort, Other };

// Whether `now` can take the place of the file that `asset` was made from
[[nodiscard]] Match compare(const core::MediaAsset& asset, const core::MediaAsset& now, double usedSeconds) {
    if ((asset.video.has_value() && !now.video.has_value()) || (asset.audio.has_value() && !now.audio.has_value()) ||
        (asset.kind == core::MediaKind::Image) != (now.kind == core::MediaKind::Image)) {
        return Match::Other;
    }
    // Assets imported offline from `.xml` / `.edl` have never been probed yet (`codecName` empty),
    // so only stream presence and required timeline span (`usedSeconds`) are known.
    const bool wasProbed =
        (asset.video.has_value() && !asset.video->codecName.empty()) ||
        (asset.audio.has_value() && !asset.audio->codecName.empty());
    if (asset.kind == core::MediaKind::Image) {
        if (!wasProbed) return Match::Same;
        return asset.video->width == now.video->width && asset.video->height == now.video->height ? Match::Same : Match::Usable;
    }
    const double before = asset.duration.toSecondsDouble();
    const double after = now.duration.toSecondsDouble();
    const double requiredSeconds = wasProbed ? std::min(usedSeconds, before) : usedSeconds;
    if (after + 0.1 < requiredSeconds) return Match::TooShort;
    if (!wasProbed) return Match::Same;
    const bool sameSize = !asset.video.has_value() ||
                          (asset.video->width == now.video->width && asset.video->height == now.video->height);
    return sameSize && std::abs(before - after) <= 0.1 ? Match::Same : Match::Usable;
}

} // namespace

ProjectFilesController::ProjectFilesController(ProjectController& projectController,
                                               MediaBinModel& mediaBinModel,
                                               PlaybackController& playbackController,
                                               FontController& fontController,
                                               ImageStudioController& imageStudioController,
                                               QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel),
      playbackController_(playbackController),
      fontController_(fontController),
      imageStudioController_(imageStudioController) {
    checker_.setMaxThreadCount(1);
    searcher_.setMaxThreadCount(1);
    collector_.setMaxThreadCount(1);
    checkTimer_.setSingleShot(true);
    checkTimer_.setInterval(300);
    connect(&checkTimer_, &QTimer::timeout, this, &ProjectFilesController::startCheck);

    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        stopSearch();
        checked_.clear();
        ++checkRequest_; // The answer about the project before is worth nothing
        missing_.clear();
        message_.clear();
        messageIsError_ = false;
        Q_EMIT missingChanged();
        Q_EMIT stateChanged();
        addProjectFonts();
        check();
    });
    connect(&projectController_, &ProjectController::projectMutated, this, [this] {
        if (!checkTimer_.isActive()) checkTimer_.start(); // Looks at the disk only when the files are others
    });
    connect(&playbackController_, &PlaybackController::playbackStateChanged, this, [this](bool playing) { playing_ = playing; });
    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        // Somebody may have moved files, or connected a disk
        connect(app, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state == Qt::ApplicationActive) check();
        });
    }
}

ProjectFilesController::~ProjectFilesController() {
    shutdown();
}

void ProjectFilesController::shutdown() {
    if (shutDown_) return;
    shutDown_ = true;
    checkTimer_.stop();
    searchStop_.request_stop();
    collectStop_.request_stop();
    checker_.clear();
    checker_.waitForDone();
    searcher_.waitForDone();
    collector_.waitForDone();
}

// ---- Missing files ----------------------------------------------------------------------------

QVariantList ProjectFilesController::missing() const {
    QVariantList out;
    for (const core::ProjectFile& file : missing_) {
        QString name = toQString(file.path.filename());
        if (!file.assets.empty()) {
            const auto it = projectController_.project().assets.find(file.assets.front());
            if (it != projectController_.project().assets.end()) name = QString::fromStdString(it->second.name);
        }
        out.push_back(QVariantMap{{QStringLiteral("path"), toQString(file.path)},
                                  {QStringLiteral("name"), name},
                                  {QStringLiteral("folder"), toQString(file.path.parent_path())},
                                  {QStringLiteral("kind"), kindText(file.kind)},
                                  {QStringLiteral("isMedia"), file.kind == core::ProjectFileKind::Media}});
    }
    return out;
}

void ProjectFilesController::check() {
    if (shutDown_) return;
    checked_.clear();
    checkTimer_.start();
}

void ProjectFilesController::startCheck() {
    if (shutDown_) return;
    const core::Project& project = projectController_.project();
    std::vector<core::ProjectFile> files = core::projectFiles(project);
    // Edited pictures are made again from their originals without being asked
    std::erase_if(files, [&](const core::ProjectFile& file) {
        return file.kind == core::ProjectFileKind::Media && std::all_of(file.assets.begin(), file.assets.end(), [&](const core::AssetId& id) {
            return project.assets.at(id).imageEdit.has_value();
        });
    });
    std::vector<fs::path> paths;
    paths.reserve(files.size());
    for (const core::ProjectFile& file : files) paths.push_back(file.path);
    if (paths == checked_ && !paths.empty()) return;
    checked_ = std::move(paths);
    checker_.start([this, files = std::move(files), request = ++checkRequest_]() mutable {
        std::erase_if(files, [](const core::ProjectFile& file) {
            std::error_code ec;
            return fs::exists(file.path, ec);
        });
        QMetaObject::invokeMethod(
            this,
            [this, missing = std::move(files), request]() mutable {
                if (request != checkRequest_ || shutDown_) return;
                const auto same = [](const core::ProjectFile& a, const core::ProjectFile& b) { return a.path == b.path && a.assets == b.assets; };
                if (std::equal(missing.begin(), missing.end(), missing_.begin(), missing_.end(), same)) return;
                const bool fewer = missing.size() < missing_.size();
                missing_ = std::move(missing);
                std::set<core::AssetId> assets;
                for (const core::ProjectFile& file : missing_) assets.insert(file.assets.begin(), file.assets.end());
                mediaBinModel_.setMissing(std::move(assets));
                Q_EMIT missingChanged();
                if (fewer) {
                    imageStudioController_.restoreMissingPictures();
                    playbackController_.requestFrameRefresh();
                }
            },
            Qt::QueuedConnection);
    });
}

void ProjectFilesController::say(const QString& message, bool isError) {
    message_ = message;
    messageIsError_ = isError;
    Q_EMIT stateChanged();
}

void ProjectFilesController::clearMessage() {
    if (!message_.isEmpty()) say({}, false);
}

std::vector<ProjectFilesController::Wanted> ProjectFilesController::wanted() const {
    const core::Project& project = projectController_.project();
    std::vector<Wanted> out;
    for (const core::ProjectFile& file : missing_) {
        Wanted one{file, {}, 0.0};
        for (const core::AssetId& id : file.assets) {
            if (const auto it = project.assets.find(id); it != project.assets.end() && it->second.filePath == file.path) {
                one.assets.push_back(it->second);
                one.usedSeconds = std::max(one.usedSeconds, core::usedSeconds(project, id));
            }
        }
        if (file.kind != core::ProjectFileKind::Media || !one.assets.empty()) out.push_back(std::move(one));
    }
    return out;
}

void ProjectFilesController::search(std::function<Found(const std::vector<Wanted>&, const std::stop_token&)> work) {
    if (shutDown_ || searching_) return;
    std::vector<Wanted> files = wanted();
    if (files.empty()) return;
    searchStop_ = std::stop_source();
    searching_ = true;
    say(QStringLiteral("Searching..."), false);
    searcher_.start([this, files = std::move(files), work = std::move(work), stop = searchStop_.get_token()] {
        Found found = work(files, stop);
        QMetaObject::invokeMethod(
            this,
            [this, stop, asked = files.size(), found = std::move(found)]() mutable {
                if (shutDown_) return;
                searching_ = false;
                if (stop.stop_requested()) {
                    say(QStringLiteral("Search stopped"), false);
                } else {
                    use(std::move(found), asked);
                }
            },
            Qt::QueuedConnection);
    });
}

void ProjectFilesController::stopSearch() {
    searchStop_.request_stop();
}

void ProjectFilesController::use(Found found, std::size_t asked) {
    if (found.files == 0) {
        say(found.problem.isEmpty() ? QStringLiteral("None of the missing files are in this folder") : found.problem, true);
        return;
    }
    if (!projectController_.executeCommand(std::make_unique<core::RelinkFilesCommand>(std::move(found.media), std::move(found.others)))) {
        say(projectController_.statusMessage(), true);
        return;
    }
    say(found.files >= asked ? QStringLiteral("All files are found")
                             : QStringLiteral("%1 found, %2 still missing").arg(filesText(found.files)).arg(asked - found.files),
        false);
    check();
}

namespace {

// Reads the file and adds it to the result when it is what the project needs
template <typename Wanted, typename Found>
[[nodiscard]] Match accept(const Wanted& wanted, const fs::path& candidate, bool onlySame, Found& found) {
    if (wanted.file.kind != core::ProjectFileKind::Media) {
        found.others.emplace(wanted.file.path, candidate);
        ++found.files;
        return Match::Same;
    }
    const auto probed = media::MediaProber::probeFile(candidate, wanted.assets.front().id);
    if (!probed) return Match::Other;
    Match worst = Match::Same;
    for (const core::MediaAsset& asset : wanted.assets) {
        worst = std::max(worst, compare(asset, probed->asset, wanted.usedSeconds));
    }
    if (worst > (onlySame ? Match::Same : Match::Usable)) return worst;
    const auto [size, ticks] = core::captureMediaFileSignature(candidate);
    for (const core::MediaAsset& asset : wanted.assets) {
        found.media.push_back({asset.id, probed->asset, size, ticks});
    }
    ++found.files;
    return worst;
}

} // namespace

void ProjectFilesController::searchFolder(const QUrl& folder) {
    const fs::path root = toPath(folder);
    if (root.empty()) return;
    search([root](const std::vector<Wanted>& files, const std::stop_token& stop) {
        Found found;
        std::map<QString, std::vector<fs::path>> named;
        for (const Wanted& file : files) named[lowerName(file.file.path)];
        std::error_code ec;
        std::size_t seen = 0;
        auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
        for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (stop.stop_requested()) return found;
            if (++seen > kMaxSearchedFiles) break;
            if (it.depth() >= kMaxSearchDepth) it.disable_recursion_pending();
            const auto name = named.find(lowerName(it->path()));
            std::error_code type;
            if (name != named.end() && it->is_regular_file(type)) name->second.push_back(it->path());
        }
        for (const Wanted& file : files) {
            std::vector<fs::path> candidates = named[lowerName(file.file.path)];
            std::stable_sort(candidates.begin(), candidates.end(), [&](const fs::path& a, const fs::path& b) {
                return sameFolders(a, file.file.path) > sameFolders(b, file.file.path);
            });
            if (candidates.size() > kMaxCandidates) candidates.resize(kMaxCandidates);
            for (const fs::path& candidate : candidates) {
                if (stop.stop_requested()) return found;
                if (accept(file, candidate, true, found) == Match::Same) break;
            }
        }
        if (found.files == 0 && seen > kMaxSearchedFiles) {
            found.problem = QStringLiteral("This folder has too many files. Choose a smaller one.");
        } else if (found.files == 0 && std::any_of(named.begin(), named.end(), [](const auto& n) { return !n.second.empty(); })) {
            found.problem = QStringLiteral("There are files with the same names, but their length or size is different. "
                                           "Choose the right file yourself if you want to use one of them.");
        }
        return found;
    });
}

void ProjectFilesController::chooseFile(const QString& missingPath, const QUrl& file) {
    const fs::path chosen = toPath(file);
    const fs::path old = fs::path(missingPath.toStdU16String());
    if (chosen.empty()) return;
    search([old, chosen](const std::vector<Wanted>& files, const std::stop_token& stop) {
        Found found;
        const auto it = std::find_if(files.begin(), files.end(), [&](const Wanted& w) { return w.file.path == old; });
        if (it == files.end()) return found;
        const QString name = toQString(chosen.filename());
        switch (accept(*it, chosen, false, found)) {
            case Match::TooShort:
                found.problem = QStringLiteral("\"%1\" is too short: your clips use the first %2 seconds of the missing file")
                                    .arg(name)
                                    .arg(it->usedSeconds, 0, 'f', 1);
                return found;
            case Match::Other:
                found.problem = QStringLiteral("\"%1\" is another kind of file than the missing one").arg(name);
                return found;
            default: break;
        }
        // The others often moved in the same way
        fs::path from = old.parent_path();
        fs::path to = chosen.parent_path();
        std::vector<std::pair<fs::path, fs::path>> moves{{from, to}};
        while (from.has_filename() && to.has_filename() && lowerName(from) == lowerName(to)) {
            from = from.parent_path();
            to = to.parent_path();
            moves.emplace_back(from, to);
        }
        for (const Wanted& other : files) {
            if (stop.stop_requested()) return found;
            if (other.file.path == old) continue;
            for (const auto& [before, after] : moves) {
                const fs::path rest = core::pathBelow(other.file.path, before);
                std::error_code ec;
                if (!rest.empty() && fs::is_regular_file(after / rest, ec) &&
                    accept(other, after / rest, true, found) == Match::Same) {
                    break;
                }
            }
        }
        return found;
    });
}

void ProjectFilesController::addProjectFonts() {
    const fs::path file = fs::path(projectController_.currentFilePath().toStdU16String());
    if (file.empty()) return;
    for (const std::string& family : core::projectFonts(projectController_.project())) {
        if (!fontController_.isAvailable(QString::fromStdString(family))) {
            fontController_.addFromFolder(file.parent_path() / "Fonts");
            return;
        }
    }
}

// ---- One folder -------------------------------------------------------------------------------

core::CollectChoices ProjectFilesController::choices(QStringList* installedFonts) const {
    core::CollectChoices out;
    const fs::path file = fs::path(projectController_.currentFilePath().toStdU16String());
    out.name = (file.empty() ? projectController_.projectName() : toQString(file.stem())).toStdString();
    out.onlyUsed = onlyUsed_;
    std::set<fs::path> fonts;
    for (const std::string& family : core::projectFonts(projectController_.project())) {
        const QString name = QString::fromStdString(family);
        if (const fs::path font = fontController_.fileOf(name); !font.empty()) {
            fonts.insert(font);
        } else if (installedFonts != nullptr && !name.startsWith(QLatin1String("Segoe UI"))) {
            installedFonts->push_back(name);
        }
    }
    out.fonts.assign(fonts.begin(), fonts.end());
    return out;
}

void ProjectFilesController::setOnlyUsed(bool on) {
    if (onlyUsed_ == on || collecting_) return;
    onlyUsed_ = on;
    measure();
}

void ProjectFilesController::openCollect() {
    if (collecting_) return;
    collectMessage_.clear();
    collectFailed_ = false;
    collectedFile_.clear();
    measure();
}

void ProjectFilesController::measure() {
    if (shutDown_) return;
    QStringList installed;
    const core::CollectChoices what = choices(&installed);
    collectNote_ = installed.isEmpty() ? QString()
                                       : QStringLiteral("Not copied, because they are installed on this computer: %1").arg(installed.join(QStringLiteral(", ")));
    collectSummary_ = QStringLiteral("Counting...");
    Q_EMIT collectChanged();
    checker_.start([this, what, project = projectController_.project(), request = ++measureRequest_] {
        const core::CollectSize size = core::measureCollection(project, what);
        QMetaObject::invokeMethod(
            this,
            [this, size, request] {
                if (request != measureRequest_) return;
                collectSummary_ = QStringLiteral("%1, %2").arg(filesText(size.files), sizeText(size.bytes));
                if (!size.missing.empty()) {
                    collectSummary_ += QStringLiteral(". %1 missing and will not be in the copy.")
                                           .arg(size.missing.size() == 1 ? QStringLiteral("1 file is") : QStringLiteral("%1 files are").arg(size.missing.size()));
                }
                Q_EMIT collectChanged();
            },
            Qt::QueuedConnection);
    });
}

bool ProjectFilesController::collect(const QUrl& parentFolder) {
    const fs::path parent = toPath(parentFolder);
    if (shutDown_ || collecting_ || parent.empty()) return false;
    core::CollectChoices what = choices(nullptr);
    collecting_ = true;
    collectProgress_ = 0.0;
    collectMessage_ = QStringLiteral("Copying...");
    collectFailed_ = false;
    collectedFile_.clear();
    collectStop_ = std::stop_source();
    Q_EMIT collectChanged();
    Q_EMIT collectProgressChanged();
    collector_.start([this, what = std::move(what), parent, project = projectController_.project(), stop = collectStop_.get_token()]() mutable {
        what.folder = core::freeFolder(parent, what.name);
        auto lastReport = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        const auto result = core::collectProject(
            std::move(project), what,
            [&](const core::CollectProgress& now) {
                if (playing_) std::this_thread::sleep_for(std::chrono::milliseconds(15)); // Leaves the disk to the playback
                const auto time = std::chrono::steady_clock::now();
                if (time - lastReport < std::chrono::milliseconds(100)) return;
                lastReport = time;
                const double part = now.totalBytes > 0 ? static_cast<double>(now.doneBytes) / static_cast<double>(now.totalBytes) : 0.0;
                QMetaObject::invokeMethod(
                    this,
                    [this, part, file = now.file, files = now.files] {
                        if (!collecting_) return;
                        collectProgress_ = part;
                        collectMessage_ = QStringLiteral("Copying file %1 of %2").arg(file).arg(files);
                        Q_EMIT collectProgressChanged();
                        Q_EMIT collectChanged();
                    },
                    Qt::QueuedConnection);
            },
            stop);
        QMetaObject::invokeMethod(
            this,
            [this, result] {
                collecting_ = false;
                collectFailed_ = !result && result.error().code != core::ErrorCode::Cancelled;
                if (result) {
                    collectProgress_ = 1.0;
                    collectedFile_ = toQString(result->projectFile);
                    collectMessage_ = QStringLiteral("Done: %1, %2").arg(filesText(result->files), sizeText(result->bytes));
                } else {
                    collectProgress_ = 0.0;
                    collectMessage_ = collectFailed_ ? QString::fromStdString(result.error().message)
                                                     : QStringLiteral("Stopped. Nothing was left behind.");
                }
                Q_EMIT collectProgressChanged();
                Q_EMIT collectChanged();
            },
            Qt::QueuedConnection);
    });
    return true;
}

void ProjectFilesController::stopCollect() {
    collectStop_.request_stop();
}

namespace {

constexpr std::size_t kMaxCloudFolders = 16;

[[nodiscard]] QString normalizeDirKey(const fs::path& p) {
    QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(toQString(p)));
#ifdef _WIN32
    cleaned = cleaned.toLower();
#endif
    return cleaned;
}

[[nodiscard]] fs::path freeBackupFile(const fs::path& dir, const std::string& baseName) {
    const std::string safe = core::safeFileName(baseName.empty() ? std::string("Untitled Project") : baseName);
    const std::string stamp =
        QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH-mm")).toStdString();
    fs::path candidate = dir / (safe + " - " + stamp + ".cutpro");
    std::error_code ec;
    if (!fs::exists(candidate, ec)) {
        return candidate;
    }
    for (int n = 2; n < 1000; ++n) {
        candidate = dir / (safe + " - " + stamp + " (" + std::to_string(n) + ").cutpro");
        ec.clear();
        if (!fs::exists(candidate, ec)) {
            return candidate;
        }
    }
    return dir / (safe + " - " + stamp + ".cutpro");
}

} // namespace

void ProjectFilesController::scanCloudFolders() {
    if (shutDown_) {
        return;
    }
    scanningCloudFolders_ = true;
    Q_EMIT cloudFoldersChanged();

    const QString home = QDir::homePath();
    const QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QString oneDriveComm = env.value(QStringLiteral("OneDriveCommercial"));
    const QString oneDriveCons = env.value(QStringLiteral("OneDriveConsumer"));
    const QString oneDrive = env.value(QStringLiteral("OneDrive"));
    const std::uint64_t req = ++cloudScanRequest_;

    checker_.start([this, req, home, oneDriveComm, oneDriveCons, oneDrive]() {
        struct Candidate {
            QString id;
            QString provider;
            fs::path path;
        };
        std::vector<Candidate> candidates;
        auto addHomeRel = [&](const char* id, const char* provider, const char* rel) {
            if (!home.isEmpty()) {
                candidates.push_back({QString::fromLatin1(id),
                                      QString::fromLatin1(provider),
                                      fs::path(QDir(home).filePath(QString::fromLatin1(rel)).toStdU16String())});
            }
        };
        auto addEnv = [&](const char* id, const char* provider, const QString& val) {
            if (!val.trimmed().isEmpty()) {
                candidates.push_back({QString::fromLatin1(id),
                                      QString::fromLatin1(provider),
                                      fs::path(val.trimmed().toStdU16String())});
            }
        };

#ifdef _WIN32
        for (char drive = 'D'; drive <= 'Z'; ++drive) {
            const QString root = QStringLiteral("%1:/").arg(QLatin1Char(drive));
            candidates.push_back({QStringLiteral("gdrive"), QStringLiteral("Google Drive"),
                                  fs::path((root + QStringLiteral("My Drive")).toStdU16String())});
            candidates.push_back({QStringLiteral("mega"), QStringLiteral("MEGA"),
                                  fs::path((root + QStringLiteral("MEGA")).toStdU16String())});
        }
#endif
        addHomeRel("gdrive", "Google Drive", "Google Drive");
        addHomeRel("gdrive", "Google Drive", "My Drive");
        addHomeRel("mega", "MEGA", "MEGA");
        addHomeRel("mega", "MEGA", "Documents/MEGA");
        addEnv("onedrive", "OneDrive", oneDriveComm);
        addEnv("onedrive", "OneDrive", oneDriveCons);
        addEnv("onedrive", "OneDrive", oneDrive);
        addHomeRel("onedrive", "OneDrive", "OneDrive");
        addHomeRel("dropbox", "Dropbox", "Dropbox");
        addHomeRel("terabox", "TeraBox", "TeraBox");
        addHomeRel("terabox", "TeraBox", "Documents/TeraBox");

        QVariantList found;
        std::set<QString> seen;
        for (const Candidate& c : candidates) {
            if (shutDown_ || static_cast<std::size_t>(found.size()) >= kMaxCloudFolders) {
                break;
            }
            std::error_code ec;
            if (!fs::is_directory(c.path, ec) || ec) {
                continue;
            }
            const QString key = normalizeDirKey(c.path);
            if (!seen.insert(key).second) {
                continue;
            }
            QVariantMap item;
            item.insert(QStringLiteral("id"), c.id);
            item.insert(QStringLiteral("provider"), c.provider);
            item.insert(QStringLiteral("path"), QDir::toNativeSeparators(toQString(c.path)));
            found.push_back(std::move(item));
        }

        QMetaObject::invokeMethod(
            this,
            [this, req, found = std::move(found)]() mutable {
                if (shutDown_ || req != cloudScanRequest_) {
                    return;
                }
                scanningCloudFolders_ = false;
                cloudFolders_ = std::move(found);
                Q_EMIT cloudFoldersChanged();
            },
            Qt::QueuedConnection);
    });
}

bool ProjectFilesController::backupDraftToFolder(const QUrl& parentFolder, bool fullBackup) {
    const QString local = parentFolder.isLocalFile() ? parentFolder.toLocalFile() : parentFolder.toString();
    return backupDraftToPath(local, fullBackup);
}

bool ProjectFilesController::backupDraftToPath(const QString& parentFolderPath, bool fullBackup) {
    const QString trimmed = parentFolderPath.trimmed();
    if (shutDown_ || collecting_ || trimmed.isEmpty()) {
        return false;
    }
    const fs::path base = fs::path(trimmed.toStdU16String()).make_preferred();
    if (base.empty()) {
        return false;
    }
    const fs::path backupRoot = base / "CutPro Backups";

    if (fullBackup) {
        core::CollectChoices what = choices(nullptr);
        collecting_ = true;
        collectProgress_ = 0.0;
        collectMessage_ = QStringLiteral("Backing up draft and media...");
        collectFailed_ = false;
        collectedFile_.clear();
        collectStop_ = std::stop_source();
        Q_EMIT collectChanged();
        Q_EMIT collectProgressChanged();

        collector_.start([this, what = std::move(what), backupRoot, project = projectController_.project(), stop = collectStop_.get_token()]() mutable {
            std::error_code mkEc;
            fs::create_directories(backupRoot, mkEc);
            if (mkEc) {
                const QString errMsg = QStringLiteral("Could not create backup folder.");
                QMetaObject::invokeMethod(
                    this,
                    [this, errMsg]() {
                        collecting_ = false;
                        collectFailed_ = true;
                        collectProgress_ = 0.0;
                        collectMessage_ = errMsg;
                        Q_EMIT collectProgressChanged();
                        Q_EMIT collectChanged();
                    },
                    Qt::QueuedConnection);
                return;
            }
            what.folder = core::freeFolder(backupRoot, what.name);
            auto lastReport = std::chrono::steady_clock::now() - std::chrono::seconds(1);
            const auto result = core::collectProject(
                std::move(project), what,
                [&](const core::CollectProgress& now) {
                    if (playing_) std::this_thread::sleep_for(std::chrono::milliseconds(15));
                    const auto time = std::chrono::steady_clock::now();
                    if (time - lastReport < std::chrono::milliseconds(100)) return;
                    lastReport = time;
                    const double part = now.totalBytes > 0
                                            ? static_cast<double>(now.doneBytes) / static_cast<double>(now.totalBytes)
                                            : 0.0;
                    QMetaObject::invokeMethod(
                        this,
                        [this, part, file = now.file, files = now.files]() {
                            if (!collecting_) return;
                            collectProgress_ = part;
                            collectMessage_ = QStringLiteral("Copying file %1 of %2").arg(file).arg(files);
                            Q_EMIT collectProgressChanged();
                            Q_EMIT collectChanged();
                        },
                        Qt::QueuedConnection);
                },
                stop);
            QMetaObject::invokeMethod(
                this,
                [this, result]() {
                    collecting_ = false;
                    collectFailed_ = !result && result.error().code != core::ErrorCode::Cancelled;
                    if (result) {
                        collectProgress_ = 1.0;
                        collectedFile_ = toQString(result->projectFile);
                        collectMessage_ = QStringLiteral("Backup done: %1, %2")
                                              .arg(filesText(result->files), sizeText(result->bytes));
                    } else {
                        collectProgress_ = 0.0;
                        collectMessage_ = collectFailed_
                                              ? QString::fromStdString(result.error().message)
                                              : QStringLiteral("Stopped. Nothing was left behind.");
                    }
                    Q_EMIT collectProgressChanged();
                    Q_EMIT collectChanged();
                },
                Qt::QueuedConnection);
        });
        return true;
    }

    // Draft-only (.cutpro) atomic backup — fast & lightweight
    const core::CollectChoices what = choices(nullptr);
    collecting_ = true;
    collectProgress_ = 0.25;
    collectMessage_ = QStringLiteral("Saving draft backup...");
    collectFailed_ = false;
    collectedFile_.clear();
    collectStop_ = std::stop_source();
    Q_EMIT collectChanged();
    Q_EMIT collectProgressChanged();

    collector_.start([this, name = what.name, backupRoot, project = projectController_.project()]() mutable {
        std::error_code mkEc;
        fs::create_directories(backupRoot, mkEc);
        if (mkEc) {
            QMetaObject::invokeMethod(
                this,
                [this]() {
                    collecting_ = false;
                    collectFailed_ = true;
                    collectProgress_ = 0.0;
                    collectMessage_ = QStringLiteral("Could not create backup folder.");
                    Q_EMIT collectProgressChanged();
                    Q_EMIT collectChanged();
                },
                Qt::QueuedConnection);
            return;
        }
        const fs::path target = freeBackupFile(backupRoot, name);
        const auto saved = core::saveProjectToFile(project, target);
        std::uint64_t bytes = 0;
        if (saved) {
            std::error_code szEc;
            bytes = fs::file_size(target, szEc);
        }
        QMetaObject::invokeMethod(
            this,
            [this, saved, target, bytes]() {
                collecting_ = false;
                collectFailed_ = !saved;
                if (saved) {
                    collectProgress_ = 1.0;
                    collectedFile_ = toQString(target);
                    collectMessage_ = QStringLiteral("Draft backed up (%1)").arg(sizeText(bytes));
                } else {
                    collectProgress_ = 0.0;
                    collectMessage_ = QString::fromStdString(saved.error().message);
                }
                Q_EMIT collectProgressChanged();
                Q_EMIT collectChanged();
            },
            Qt::QueuedConnection);
    });
    return true;
}

} // namespace cutpro::app
