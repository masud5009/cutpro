#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"

#include <cutpro/core/commands/marker_commands.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>

namespace cutpro::app {

// Markers of the active sequence. Every change is one undo step.
class MarkerController : public QObject {
    Q_OBJECT

    // In time order: `{id, seconds, name, note, colorIndex, color}`
    Q_PROPERTY(QVariantList markers READ markers NOTIFY markersChanged)
    Q_PROPERTY(int count READ count NOTIFY markersChanged)
    Q_PROPERTY(QStringList colors READ colors CONSTANT)
    // Color for the next marker
    Q_PROPERTY(int nextColor READ nextColor WRITE setNextColor NOTIFY nextColorChanged)

public:
    MarkerController(ProjectController& projectController,
                     PlaybackController& playbackController,
                     QObject* parent = nullptr);

    [[nodiscard]] QVariantList markers() const { return markers_; }
    [[nodiscard]] int count() const { return static_cast<int>(markers_.size()); }
    [[nodiscard]] QStringList colors() const;
    [[nodiscard]] int nextColor() const noexcept { return nextColor_; }
    void setNextColor(int index);

    // At the playhead when `seconds` is negative. Returns the id, also of a marker that was there.
    Q_INVOKABLE QString add(double seconds = -1.0);
    Q_INVOKABLE bool move(const QString& id, double seconds);
    Q_INVOKABLE bool edit(const QString& id, const QString& name, const QString& note, int colorIndex);
    Q_INVOKABLE bool remove(const QString& id);
    Q_INVOKABLE bool removeAll();
    Q_INVOKABLE bool goToNext();
    Q_INVOKABLE bool goToPrevious();

Q_SIGNALS:
    void markersChanged();
    void nextColorChanged();

private:
    void refresh();
    bool run(const char* description, core::EditMarkersCommand::Edit edit);
    [[nodiscard]] core::RationalTime frameAt(double seconds) const;

    ProjectController& projectController_;
    PlaybackController& playbackController_;
    QVariantList markers_;
    int nextColor_ = 0;
};

} // namespace cutpro::app
