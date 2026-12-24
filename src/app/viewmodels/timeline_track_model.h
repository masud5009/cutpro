#pragma once

#include "controllers/project_controller.h"
#include "viewmodels/media_bin_model.h"

#include <QAbstractListModel>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <vector>

namespace cutpro::app {

// Virtualized multi-track timeline viewmodel (`QAbstractListModel`).
// Orders video/caption tracks top-down above audio tracks, and filters each track's
// `VisibleClipsRole` and `VisibleTransitionsRole` strictly to `[viewportStartSec, viewportEndSec]`
// (plus overscan & selected item) so QML only instantiates visible viewport items.
class TimelineTrackModel : public QAbstractListModel {
    Q_OBJECT

    Q_PROPERTY(int count READ rowCount NOTIFY tracksChanged)

public:
    enum Roles {
        TrackIdRole = Qt::UserRole + 1,
        TrackNameRole,
        TrackTypeStringRole,
        IsVideoTrackRole,
        MutedRole,
        SoloRole,
        LockedRole,
        SyncLockRole,
        MagneticRole,
        ClipCountRole,
        VisibleClipsRole,
        VisibleTransitionsRole,
    };
    Q_ENUM(Roles)

    TimelineTrackModel(ProjectController& projectController,
                       const MediaBinModel& mediaBinModel,
                       QObject* parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    void setViewportRange(double startSec, double endSec);
    void setSelectedClipId(const QString& clipId);
    void setSelectedClipIds(const QStringList& clipIds);
    void setSelectedTransitionId(const QString& transitionId);

    [[nodiscard]] QString trackIdAtRow(int row) const;

public Q_SLOTS:
    void rebuildTrackOrder();
    void notifyClipsUpdated();

Q_SIGNALS:
    void tracksChanged();

private:
    ProjectController& projectController_;
    const MediaBinModel& mediaBinModel_;
    std::vector<core::TrackId> displayTrackOrder_;
    double viewportStartSec_ = 0.0;
    double viewportEndSec_ = 60.0;
    QString selectedClipId_;
    QSet<QString> selectedClipIds_;
    QString selectedTransitionId_;
};

} // namespace cutpro::app
