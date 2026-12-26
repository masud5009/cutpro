#include "viewmodels/timeline_clip_model.h"

#include <QSet>
#include <QString>
#include <QVariantMap>

namespace cutpro::app {

namespace {

[[nodiscard]] QVariant clipIdOf(const QVariant& clip) {
    return clip.toMap().value(QStringLiteral("clipId"));
}

} // namespace

int TimelineClipModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(clips_.size());
}

QVariant TimelineClipModel::data(const QModelIndex& index, int role) const {
    if (role != ClipRole || !index.isValid() || index.row() < 0 || index.row() >= clips_.size()) {
        return {};
    }
    return clips_.at(index.row());
}

QHash<int, QByteArray> TimelineClipModel::roleNames() const {
    return {{ClipRole, "clip"}};
}

int TimelineClipModel::rowOf(const QVariant& clipId, int firstRow) const {
    for (int row = firstRow; row < clips_.size(); ++row) {
        if (clipIdOf(clips_.at(row)) == clipId) {
            return row;
        }
    }
    return -1;
}

void TimelineClipModel::setClips(const QVariantList& clips) {
    QSet<QString> nextIds;
    nextIds.reserve(clips.size());
    for (const QVariant& clip : clips) {
        nextIds.insert(clipIdOf(clip).toString());
    }
    for (int row = static_cast<int>(clips_.size()) - 1; row >= 0; --row) {
        if (!nextIds.contains(clipIdOf(clips_.at(row)).toString())) {
            beginRemoveRows({}, row, row);
            clips_.removeAt(row);
            endRemoveRows();
        }
    }

    for (int row = 0; row < clips.size(); ++row) {
        const QVariant& next = clips.at(row);
        const int current = rowOf(clipIdOf(next), row);
        if (current < 0) {
            beginInsertRows({}, row, row);
            clips_.insert(row, next);
            endInsertRows();
            continue;
        }
        if (current != row) {
            beginMoveRows({}, current, current, {}, row);
            clips_.move(current, row);
            endMoveRows();
        }
        if (clips_.at(row) != next) {
            clips_[row] = next;
            Q_EMIT dataChanged(index(row), index(row), {ClipRole});
        }
    }
}

} // namespace cutpro::app
