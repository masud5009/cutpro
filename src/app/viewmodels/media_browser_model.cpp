#include "viewmodels/media_browser_model.h"

#include <cutpro/core/commands/color_grade_commands.h>
#include <cutpro/core/commands/media_library_commands.h>

#include <QCollator>

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>
#include <utility>

namespace cutpro::app {

namespace {

[[nodiscard]] core::MediaFolderId folderIdOf(const QString& id) {
    return core::MediaFolderId{id.toStdString()};
}

[[nodiscard]] core::MediaFolderId newFolderId() {
    static std::uint64_t made = 0;
    return core::MediaFolderId{"folder_" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + "_" +
                               std::to_string(++made)};
}

} // namespace

QString MediaBrowserModel::Row::key() const {
    return folder.empty() ? QStringLiteral("file:") + QString::fromStdString(asset.value())
                          : QStringLiteral("folder:") + QString::fromStdString(folder.value());
}

MediaBrowserModel::MediaBrowserModel(ProjectController& projectController, MediaBinModel& mediaBinModel, QObject* parent)
    : QAbstractListModel(parent), projectController_(projectController), mediaBinModel_(mediaBinModel) {
    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        folder_ = core::MediaFolderId{};
        mediaBinModel_.setImportFolder(folder_);
        selection_.clear();
        if (!query_.isEmpty()) {
            query_.clear();
            Q_EMIT queryChanged();
        }
        refresh();
        Q_EMIT folderChanged();
        Q_EMIT selectionChanged();
    });
    connect(&projectController_, &ProjectController::projectMutated, this, &MediaBrowserModel::refresh);
    connect(&mediaBinModel_, &QAbstractItemModel::modelReset, this, &MediaBrowserModel::refresh);
    connect(&mediaBinModel_, &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex&, const QModelIndex&, const QList<int>& roles) {
                if (!rows_.empty()) Q_EMIT dataChanged(index(0, 0), index(static_cast<int>(rows_.size()) - 1, 0), roles);
            });
    connect(&mediaBinModel_, &MediaBinModel::selectedAssetChanged, this, [this] {
        const QString key = QStringLiteral("file:") + mediaBinModel_.selectedAssetId();
        if (!mediaBinModel_.selectedAssetId().isEmpty() && !selection_.contains(key)) {
            lastSelected_ = key;
            setSelection({key});
        }
    });
    refresh();
}

int MediaBrowserModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QHash<int, QByteArray> MediaBrowserModel::roleNames() const {
    QHash<int, QByteArray> names = mediaBinModel_.roleNames();
    names.insert(KeyRole, "key");
    names.insert(IsFolderRole, "isFolder");
    names.insert(SelectedRole, "isSelected");
    names.insert(ItemCountRole, "itemCount");
    return names;
}

QVariant MediaBrowserModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || static_cast<std::size_t>(index.row()) >= rows_.size()) return {};
    const Row& row = rows_[static_cast<std::size_t>(index.row())];
    const bool isFolder = !row.folder.empty();
    if (role == KeyRole) return row.key();
    if (role == IsFolderRole) return isFolder;
    if (role == SelectedRole) return selection_.contains(row.key());
    if (!isFolder) {
        return role == ItemCountRole ? QVariant(0) : mediaBinModel_.data(mediaBinModel_.index(row.source, 0), role);
    }
    const core::Project& project = projectController_.project();
    switch (role) {
        case Qt::DisplayRole:
        case MediaBinModel::NameRole: {
            const core::MediaFolder* folder = core::findMediaFolder(project, row.folder);
            return folder != nullptr ? QString::fromStdString(folder->name) : QString();
        }
        case MediaBinModel::FolderIdRole: return QString::fromStdString(row.folder.value());
        case ItemCountRole: {
            const auto inside = std::count_if(project.assets.begin(), project.assets.end(), [&](const auto& entry) {
                return entry.second.folderId == row.folder && !entry.second.filePath.empty();
            });
            const auto folders = std::count_if(project.mediaFolders.begin(), project.mediaFolders.end(),
                                               [&](const core::MediaFolder& f) { return f.parentId == row.folder; });
            return static_cast<int>(inside + folders);
        }
        // The rest belongs to files; QML needs a value of the right kind
        case MediaBinModel::IsVfrRole:
        case MediaBinModel::HasVideoRole:
        case MediaBinModel::HasAudioRole:
        case MediaBinModel::MissingRole: return false;
        case MediaBinModel::ProxyStatusCodeRole: return 0;
        case MediaBinModel::DurationSecondsRole:
        case MediaBinModel::ProxyProgressRole: return 0.0;
        case MediaBinModel::WaveformPeaksRole: return QVariantList();
        default: return QString();
    }
}

QVariantList MediaBrowserModel::path() const {
    QVariantList out{QVariantMap{{QStringLiteral("id"), QString()}, {QStringLiteral("name"), QStringLiteral("All media")}}};
    for (const core::MediaFolderId& id : core::mediaFolderPath(projectController_.project(), folder_)) {
        out.push_back(QVariantMap{
            {QStringLiteral("id"), QString::fromStdString(id.value())},
            {QStringLiteral("name"), QString::fromStdString(core::findMediaFolder(projectController_.project(), id)->name)}});
    }
    return out;
}

QVariantList MediaBrowserModel::allFolders() const {
    const auto& folders = projectController_.project().mediaFolders;
    QVariantList out{QVariantMap{{QStringLiteral("id"), QString()}, {QStringLiteral("name"), QStringLiteral("All media")}, {QStringLiteral("depth"), 0}}};
    QCollator names;
    names.setNumericMode(true);
    names.setCaseSensitivity(Qt::CaseInsensitive);
    const auto add = [&](const auto& self, const core::MediaFolderId& parent, int depth) -> void {
        std::vector<std::pair<QString, core::MediaFolderId>> inside;
        for (const core::MediaFolder& f : folders) {
            if (f.parentId == parent) inside.emplace_back(QString::fromStdString(f.name), f.id);
        }
        std::sort(inside.begin(), inside.end(), [&](const auto& a, const auto& b) { return names.compare(a.first, b.first) < 0; });
        for (const auto& [name, id] : inside) {
            out.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(id.value())}, {QStringLiteral("name"), name}, {QStringLiteral("depth"), depth}});
            self(self, id, depth + 1);
        }
    };
    add(add, core::MediaFolderId{}, 1);
    return out;
}

std::vector<MediaBrowserModel::Row> MediaBrowserModel::makeRows() const {
    const core::Project& project = projectController_.project();
    const QString wanted = query_.trimmed();
    QCollator names;
    names.setNumericMode(true);
    names.setCaseSensitivity(Qt::CaseInsensitive);

    struct Entry {
        Row row;
        QString name;
        double length = 0.0;
        int kind = 0;
    };
    std::vector<Entry> folders;
    for (const core::MediaFolder& f : project.mediaFolders) {
        const QString name = QString::fromStdString(f.name);
        if (wanted.isEmpty() ? f.parentId == folder_ : name.contains(wanted, Qt::CaseInsensitive)) {
            folders.push_back({Row{f.id, {}, -1}, name});
        }
    }
    std::stable_sort(folders.begin(), folders.end(), [&](const Entry& a, const Entry& b) { return names.compare(a.name, b.name) < 0; });

    std::vector<Entry> files;
    const auto& ids = mediaBinModel_.assetIds();
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto it = project.assets.find(ids[i]);
        if (it == project.assets.end()) continue;
        const core::MediaAsset& asset = it->second;
        const QString name = QString::fromStdString(asset.name);
        if (wanted.isEmpty() ? asset.folderId != folder_ : !name.contains(wanted, Qt::CaseInsensitive)) continue;
        const int kind = asset.kind == core::MediaKind::Image ? 1 : (asset.video.has_value() ? 0 : 2);
        files.push_back({Row{{}, asset.id, static_cast<int>(i)}, name, asset.duration.toSecondsDouble(), kind});
    }
    if (sorting_ != AsAdded) {
        std::stable_sort(files.begin(), files.end(), [&](const Entry& a, const Entry& b) {
            if (sorting_ == ByLength && a.length != b.length) return a.length > b.length;
            if (sorting_ == ByKind && a.kind != b.kind) return a.kind < b.kind;
            return names.compare(a.name, b.name) < 0;
        });
    }
    std::vector<Row> rows;
    rows.reserve(folders.size() + files.size());
    for (const Entry& e : folders) rows.push_back(e.row);
    for (const Entry& e : files) rows.push_back(e.row);
    return rows;
}

void MediaBrowserModel::refresh() {
    const core::Project& project = projectController_.project();
    bool otherFolders = project.mediaFolders != shownFolders_;
    if (otherFolders) shownFolders_ = project.mediaFolders;
    if (!folder_.empty() && core::findMediaFolder(project, folder_) == nullptr) {
        folder_ = core::MediaFolderId{};
        mediaBinModel_.setImportFolder(folder_);
        otherFolders = true;
    }
    std::vector<Row> rows = makeRows();
    if (rows != rows_) {
        beginResetModel();
        rows_ = std::move(rows);
        endResetModel();
        Q_EMIT rowsChanged();
    } else if (!rows_.empty()) {
        Q_EMIT dataChanged(index(0, 0), index(static_cast<int>(rows_.size()) - 1, 0));
    }
    if (otherFolders) Q_EMIT folderChanged();

    std::set<QString> left;
    for (const QString& key : selection_) {
        const bool isFolder = key.startsWith(QLatin1String("folder:"));
        const std::string id = key.mid(key.indexOf(QLatin1Char(':')) + 1).toStdString();
        if (isFolder ? core::findMediaFolder(project, core::MediaFolderId{id}) != nullptr
                     : project.assets.contains(core::AssetId{id})) {
            left.insert(key);
        }
    }
    setSelection(std::move(left));
    Q_EMIT inputColorChanged();
}

void MediaBrowserModel::setQuery(const QString& query) {
    if (query_ == query) return;
    query_ = query;
    Q_EMIT queryChanged();
    refresh();
}

void MediaBrowserModel::setSorting(int sorting) {
    sorting = std::clamp(sorting, 0, 3);
    if (sorting_ == sorting) return;
    sorting_ = sorting;
    Q_EMIT sortingChanged();
    refresh();
}

void MediaBrowserModel::openFolder(const QString& id) {
    const core::MediaFolderId folder = folderIdOf(id);
    if (!folder.empty() && core::findMediaFolder(projectController_.project(), folder) == nullptr) return;
    if (!query_.isEmpty()) {
        query_.clear();
        Q_EMIT queryChanged();
    }
    folder_ = folder;
    mediaBinModel_.setImportFolder(folder_);
    setSelection({});
    refresh();
    Q_EMIT folderChanged();
}

// ---- Selection --------------------------------------------------------------------------------

void MediaBrowserModel::setSelection(std::set<QString> selection) {
    if (selection == selection_) return;
    selection_ = std::move(selection);
    if (!rows_.empty()) Q_EMIT dataChanged(index(0, 0), index(static_cast<int>(rows_.size()) - 1, 0), {SelectedRole});
    Q_EMIT selectionChanged();
    Q_EMIT rowsChanged();
    Q_EMIT inputColorChanged();
}

void MediaBrowserModel::select(const QString& key, bool add, bool upTo) {
    const auto rowOf = [this](const QString& wanted) {
        return std::find_if(rows_.begin(), rows_.end(), [&](const Row& row) { return row.key() == wanted; });
    };
    const auto at = rowOf(key);
    if (at == rows_.end()) return;
    std::set<QString> selection = add ? selection_ : std::set<QString>{};
    if (const auto from = rowOf(lastSelected_); upTo && from != rows_.end()) {
        for (auto it = std::min(from, at); it <= std::max(from, at); ++it) selection.insert(it->key());
    } else {
        lastSelected_ = key;
        if (add && selection.contains(key)) {
            selection.erase(key);
        } else {
            selection.insert(key);
        }
    }
    const bool chosen = selection.contains(key);
    setSelection(std::move(selection));
    if (chosen && at->folder.empty()) mediaBinModel_.setSelectedAssetId(QString::fromStdString(at->asset.value()));
}

void MediaBrowserModel::selectAll() {
    std::set<QString> all;
    for (const Row& row : rows_) all.insert(row.key());
    setSelection(std::move(all));
}

std::set<core::AssetId> MediaBrowserModel::selectedAssets() const {
    std::set<core::AssetId> out;
    for (const QString& key : selection_) {
        if (key.startsWith(QLatin1String("file:"))) out.insert(core::AssetId{key.mid(5).toStdString()});
    }
    return out;
}

std::set<core::MediaFolderId> MediaBrowserModel::selectedFolders() const {
    std::set<core::MediaFolderId> out;
    for (const QString& key : selection_) {
        if (key.startsWith(QLatin1String("folder:"))) out.insert(folderIdOf(key.mid(7)));
    }
    return out;
}

// ---- Folders ----------------------------------------------------------------------------------

QString MediaBrowserModel::createFolder(const QString& name, bool withSelection) {
    const core::MediaFolder folder{newFolderId(), name.toStdString(), folder_};
    auto assets = withSelection ? selectedAssets() : std::set<core::AssetId>{};
    auto folders = withSelection ? selectedFolders() : std::set<core::MediaFolderId>{};
    const bool made = projectController_.executeCommand(std::make_unique<core::ChangeMediaFoldersCommand>(
        [folder, assets = std::move(assets), folders = std::move(folders)](core::Project& project) {
            auto added = core::addMediaFolder(project, folder);
            return added ? core::moveToMediaFolder(project, assets, folders, folder.id) : added;
        },
        "New Folder"));
    return made ? QString::fromStdString(folder.id.value()) : QString();
}

bool MediaBrowserModel::renameFolder(const QString& id, const QString& name) {
    const core::MediaFolder* folder = core::findMediaFolder(projectController_.project(), folderIdOf(id));
    if (folder == nullptr) return false;
    if (folder->name == name.trimmed().toStdString()) return true;
    return projectController_.executeCommand(std::make_unique<core::ChangeMediaFoldersCommand>(
        [id = folder->id, text = name.toStdString()](core::Project& project) { return core::renameMediaFolder(project, id, text); },
        "Rename Folder"));
}

bool MediaBrowserModel::removeFolder(const QString& id) {
    return projectController_.executeCommand(std::make_unique<core::ChangeMediaFoldersCommand>(
        [folder = folderIdOf(id)](core::Project& project) { return core::dissolveMediaFolder(project, folder); }, "Remove Folder"));
}

bool MediaBrowserModel::move(std::set<core::AssetId> assets, std::set<core::MediaFolderId> folders, const core::MediaFolderId& to) {
    if (assets.empty() && folders.empty()) return false;
    return projectController_.executeCommand(std::make_unique<core::ChangeMediaFoldersCommand>(
        [assets = std::move(assets), folders = std::move(folders), to](core::Project& project) {
            return core::moveToMediaFolder(project, assets, folders, to);
        },
        "Move to Folder"));
}

bool MediaBrowserModel::moveSelection(const QString& folderId) {
    return move(selectedAssets(), selectedFolders(), folderIdOf(folderId));
}

bool MediaBrowserModel::dropOnFolder(const QString& assetId, const QString& folderId) {
    const core::AssetId asset{assetId.toStdString()};
    auto assets = selectedAssets();
    if (!assets.contains(asset)) return move({asset}, {}, folderIdOf(folderId));
    auto folders = selectedFolders();
    folders.erase(folderIdOf(folderId));
    return move(std::move(assets), std::move(folders), folderIdOf(folderId));
}

// ---- Removing ---------------------------------------------------------------------------------

QVariantMap MediaBrowserModel::removalOfSelection() const {
    const core::Project& project = projectController_.project();
    const std::set<core::AssetId> chosen = selectedAssets();
    const core::AssetUse use = core::findAssetUse(project, chosen);
    const auto only = chosen.size() == 1 ? project.assets.find(*chosen.begin()) : project.assets.end();
    return {{QStringLiteral("files"), static_cast<int>(chosen.size())},
            {QStringLiteral("clips"), static_cast<int>(use.clips)},
            {QStringLiteral("lockedClips"), static_cast<int>(use.lockedClips)},
            {QStringLiteral("editedPictures"), static_cast<int>(use.editedPictures)},
            {QStringLiteral("multicams"), static_cast<int>(use.multicams)},
            {QStringLiteral("name"), only != project.assets.end() ? QString::fromStdString(only->second.name) : QString()}};
}

bool MediaBrowserModel::removeSelection() {
    auto assets = selectedAssets();
    return !assets.empty() && projectController_.executeCommand(std::make_unique<core::RemoveAssetsCommand>(std::move(assets)));
}

QStringList MediaBrowserModel::unusedNames() const {
    QStringList names;
    for (const core::AssetId& id : core::unusedAssets(projectController_.project())) {
        names.push_back(QString::fromStdString(projectController_.project().assets.at(id).name));
    }
    names.sort(Qt::CaseInsensitive);
    return names;
}

bool MediaBrowserModel::removeUnused() {
    auto assets = core::unusedAssets(projectController_.project());
    return !assets.empty() && projectController_.executeCommand(std::make_unique<core::RemoveAssetsCommand>(std::move(assets)));
}

// ---- Input Color Profile (per file & multi-file single-undo-step) -----------------------------

std::vector<core::AssetId> MediaBrowserModel::selectedVisualAssetIds() const {
    std::vector<core::AssetId> out;
    const auto& assets = projectController_.project().assets;
    for (const core::AssetId& id : selectedAssets()) {
        const auto it = assets.find(id);
        if (it != assets.end() && it->second.video.has_value() && !it->second.filePath.empty()) {
            out.push_back(id);
        }
    }
    return out;
}

int MediaBrowserModel::selectedVisualFiles() const {
    return static_cast<int>(selectedVisualAssetIds().size());
}

QVariantList MediaBrowserModel::inputColorProfiles() const {
    QVariantList list;
    for (const core::InputColorProfileInfo& info : core::allInputColorProfiles()) {
        list.push_back(QVariantMap{
            {QStringLiteral("id"),
             QString::fromUtf8(info.id.data(), static_cast<qsizetype>(info.id.size()))},
            {QStringLiteral("name"),
             QString::fromUtf8(info.displayName.data(),
                               static_cast<qsizetype>(info.displayName.size()))},
        });
    }
    return list;
}

QString MediaBrowserModel::selectionInputColorId() const {
    const auto ids = selectedVisualAssetIds();
    if (ids.empty()) {
        return QStringLiteral("auto");
    }
    const auto& assets = projectController_.project().assets;
    const core::InputColorProfile first = assets.at(ids.front()).inputColorProfile;
    for (std::size_t i = 1; i < ids.size(); ++i) {
        if (assets.at(ids[i]).inputColorProfile != first) {
            return QStringLiteral("mixed");
        }
    }
    const std::string_view sv = core::toString(first);
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

QString MediaBrowserModel::selectionInputColorSummary() const {
    const auto ids = selectedVisualAssetIds();
    if (ids.empty()) {
        return {};
    }
    const auto& assets = projectController_.project().assets;
    if (ids.size() == 1U) {
        const core::MediaAsset& asset = assets.at(ids.front());
        const core::InputColorProfile resolved = core::resolveAssetInputColorProfile(asset);
        const auto& info = core::inputColorProfileInfo(resolved);
        const QString disp = QString::fromUtf8(
            info.displayName.data(), static_cast<qsizetype>(info.displayName.size()));
        return (asset.inputColorProfile == core::InputColorProfile::Auto)
                   ? QStringLiteral("Auto (%1)").arg(disp)
                   : disp;
    }
    return QStringLiteral("%1 files").arg(ids.size());
}

bool MediaBrowserModel::setSelectionInputColorProfile(const QString& profileId) {
    const auto parsed = core::parseInputColorProfile(profileId.trimmed().toUtf8().toStdString());
    if (!parsed.has_value()) {
        return false;
    }
    auto ids = selectedVisualAssetIds();
    if (ids.empty()) {
        return false;
    }
    const auto& assets = projectController_.project().assets;
    const bool anyDiff = std::any_of(ids.begin(), ids.end(), [&](const core::AssetId& id) {
        return assets.at(id).inputColorProfile != *parsed;
    });
    if (!anyDiff) {
        return false;
    }
    const bool ok = projectController_.executeCommand(
        std::make_unique<core::SetAssetsInputColorCommand>(std::move(ids), *parsed));
    if (ok) {
        Q_EMIT rowsChanged();
    }
    return ok;
}

bool MediaBrowserModel::setAssetInputColorProfile(const QString& assetId, const QString& profileId) {
    const auto parsed = core::parseInputColorProfile(profileId.trimmed().toUtf8().toStdString());
    if (!parsed.has_value()) {
        return false;
    }
    const core::AssetId target{assetId.trimmed().toStdString()};
    auto chosen = selectedVisualAssetIds();
    if (std::find(chosen.begin(), chosen.end(), target) == chosen.end()) {
        const auto& assets = projectController_.project().assets;
        const auto it = assets.find(target);
        if (it == assets.end() || !it->second.video.has_value() || it->second.filePath.empty()) {
            return false;
        }
        chosen = {target};
    }
    const auto& assets = projectController_.project().assets;
    const bool anyDiff = std::any_of(chosen.begin(), chosen.end(), [&](const core::AssetId& id) {
        return assets.at(id).inputColorProfile != *parsed;
    });
    if (!anyDiff) {
        return false;
    }
    const bool ok = projectController_.executeCommand(
        std::make_unique<core::SetAssetsInputColorCommand>(std::move(chosen), *parsed));
    if (ok) {
        Q_EMIT rowsChanged();
    }
    return ok;
}

QString MediaBrowserModel::assetInputColorProfileId(const QString& assetId) const {
    const auto& assets = projectController_.project().assets;
    const auto it = assets.find(core::AssetId{assetId.trimmed().toStdString()});
    if (it == assets.end()) {
        return QStringLiteral("auto");
    }
    const std::string_view sv = core::toString(it->second.inputColorProfile);
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

QString MediaBrowserModel::assetDetectedInputColorName(const QString& assetId) const {
    const auto& assets = projectController_.project().assets;
    const auto it = assets.find(core::AssetId{assetId.trimmed().toStdString()});
    if (it == assets.end() || !it->second.video.has_value()) {
        return QStringLiteral("Rec.709");
    }
    const auto& info = core::inputColorProfileInfo(it->second.video->detectedColorProfile);
    return QString::fromUtf8(
        info.displayName.data(), static_cast<qsizetype>(info.displayName.size()));
}

} // namespace cutpro::app
