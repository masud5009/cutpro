#pragma once

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QVariantList>

namespace cutpro::app {

// Clips of one timeline lane. An update changes, moves, adds and removes single rows by clip id, so
// the QML item of a clip stays alive while it is dragged or trimmed. With its only role, delegates
// read a clip as `modelData`.
class TimelineClipModel : public QAbstractListModel {
    Q_OBJECT

public:
    enum Roles { ClipRole = Qt::UserRole + 1 };

    using QAbstractListModel::QAbstractListModel;

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = ClipRole) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    // Each entry is a map with a unique "clipId"
    void setClips(const QVariantList& clips);

private:
    [[nodiscard]] int rowOf(const QVariant& clipId, int firstRow) const;

    QVariantList clips_;
};

} // namespace cutpro::app
