#pragma once

#include "controllers/project_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/core/model/media_library.h>

#include <QAbstractListModel>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <set>
#include <vector>

namespace cutpro::app {

// What the media panel shows: the folders and files of the open folder, or everything that matches
// the search. The files themselves come from `MediaBinModel`.
class MediaBrowserModel : public QAbstractListModel {
    Q_OBJECT

    Q_PROPERTY(int count READ rowCount NOTIFY rowsChanged)
    Q_PROPERTY(QString folderId READ folderId NOTIFY folderChanged) // Empty: the top
    // `{id, name}` from the top to the open folder
    Q_PROPERTY(QVariantList path READ path NOTIFY folderChanged)
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)
    Q_PROPERTY(int sorting READ sorting WRITE setSorting NOTIFY sortingChanged)
    Q_PROPERTY(int selectionCount READ selectionCount NOTIFY selectionChanged)
    Q_PROPERTY(int selectedFiles READ selectedFiles NOTIFY selectionChanged) // Without the folders
    Q_PROPERTY(int selectedVisualFiles READ selectedVisualFiles NOTIFY selectionChanged)
    Q_PROPERTY(QVariantList inputColorProfiles READ inputColorProfiles CONSTANT)
    Q_PROPERTY(QString selectionInputColorId READ selectionInputColorId NOTIFY inputColorChanged)
    Q_PROPERTY(QString selectionInputColorSummary READ selectionInputColorSummary NOTIFY inputColorChanged)
    // `{id, name, depth}` of all folders, for the list of places to move to
    Q_PROPERTY(QVariantList allFolders READ allFolders NOTIFY folderChanged)

public:
    enum Roles {
        KeyRole = MediaBinModel::MissingRole + 100, // Of the row, for the selection
        IsFolderRole,
        SelectedRole,
        ItemCountRole, // In the folder
    };
    enum Sorting { AsAdded = 0, ByName = 1, ByLength = 2, ByKind = 3 };

    MediaBrowserModel(ProjectController& projectController, MediaBinModel& mediaBinModel, QObject* parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] QString folderId() const { return QString::fromStdString(folder_.value()); }
    [[nodiscard]] QVariantList path() const;
    [[nodiscard]] QVariantList allFolders() const;
    [[nodiscard]] const QString& query() const noexcept { return query_; }
    void setQuery(const QString& query);
    [[nodiscard]] int sorting() const noexcept { return sorting_; }
    void setSorting(int sorting);
    [[nodiscard]] int selectionCount() const noexcept { return static_cast<int>(selection_.size()); }
    [[nodiscard]] int selectedFiles() const { return static_cast<int>(selectedAssets().size()); }
    [[nodiscard]] int selectedVisualFiles() const;
    [[nodiscard]] QVariantList inputColorProfiles() const;
    [[nodiscard]] QString selectionInputColorId() const;
    [[nodiscard]] QString selectionInputColorSummary() const;

    Q_INVOKABLE void openFolder(const QString& id);
    // `add`: also this one (Ctrl); `upTo`: everything from the last one to this (Shift)
    Q_INVOKABLE void select(const QString& key, bool add = false, bool upTo = false);
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE [[nodiscard]] bool isSelected(const QString& key) const { return selection_.contains(key); }

    // Makes a folder in the open one. Gives its id, empty when that is not possible.
    Q_INVOKABLE QString createFolder(const QString& name, bool withSelection = false);
    Q_INVOKABLE bool renameFolder(const QString& id, const QString& name);
    // Its files and folders go one level up
    Q_INVOKABLE bool removeFolder(const QString& id);
    Q_INVOKABLE bool moveSelection(const QString& folderId);
    // For a file that was dragged to a folder: the whole selection when the file is part of it
    Q_INVOKABLE bool dropOnFolder(const QString& assetId, const QString& folderId);

    // `{files, clips, lockedClips, editedPictures, multicams, name}`: what goes when the files go
    Q_INVOKABLE [[nodiscard]] QVariantMap removalOfSelection() const;
    Q_INVOKABLE bool removeSelection();
    Q_INVOKABLE [[nodiscard]] QStringList unusedNames() const;
    Q_INVOKABLE bool removeUnused();
    Q_INVOKABLE bool setSelectionInputColorProfile(const QString& profileId);
    Q_INVOKABLE bool setAssetInputColorProfile(const QString& assetId, const QString& profileId);
    Q_INVOKABLE [[nodiscard]] QString assetInputColorProfileId(const QString& assetId) const;
    Q_INVOKABLE [[nodiscard]] QString assetDetectedInputColorName(const QString& assetId) const;

Q_SIGNALS:
    void rowsChanged();
    void folderChanged();
    void queryChanged();
    void sortingChanged();
    void selectionChanged();
    void inputColorChanged();

private:
    struct Row {
        core::MediaFolderId folder; // Empty for a file
        core::AssetId asset;
        int source = -1; // Row of `mediaBinModel_`
        [[nodiscard]] QString key() const;
        [[nodiscard]] friend bool operator==(const Row&, const Row&) = default;
    };

    void refresh();
    void setSelection(std::set<QString> selection);
    [[nodiscard]] std::vector<Row> makeRows() const;
    [[nodiscard]] std::set<core::AssetId> selectedAssets() const;
    [[nodiscard]] std::vector<core::AssetId> selectedVisualAssetIds() const;
    [[nodiscard]] std::set<core::MediaFolderId> selectedFolders() const;
    bool move(std::set<core::AssetId> assets, std::set<core::MediaFolderId> folders, const core::MediaFolderId& to);

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    std::vector<Row> rows_;
    std::vector<core::MediaFolder> shownFolders_;
    core::MediaFolderId folder_;
    QString query_;
    int sorting_ = AsAdded;
    std::set<QString> selection_;
    QString lastSelected_;
};

} // namespace cutpro::app
