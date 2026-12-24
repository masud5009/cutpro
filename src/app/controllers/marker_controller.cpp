#include "controllers/marker_controller.h"

#include <QVariantMap>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>

namespace cutpro::app {

namespace {

// In the order of `core::MarkerColor`
constexpr std::array<const char*, core::kMarkerColorCount> kColors{
    "#4C8DFF", "#3FBF7F", "#E8C547", "#F0883E", "#E5534B", "#A371F7"};

} // namespace

MarkerController::MarkerController(ProjectController& projectController,
                                   PlaybackController& playbackController,
                                   QObject* parent)
    : QObject(parent), projectController_(projectController), playbackController_(playbackController) {
    connect(&projectController_, &ProjectController::snapshotPublished, this, &MarkerController::refresh);
    connect(&projectController_, &ProjectController::activeSequenceChanged, this, &MarkerController::refresh);
    refresh();
}

QStringList MarkerController::colors() const {
    QStringList out;
    for (const char* color : kColors) {
        out.push_back(QString::fromLatin1(color));
    }
    return out;
}

void MarkerController::setNextColor(int index) {
    const int next = std::clamp(index, 0, static_cast<int>(kColors.size()) - 1);
    if (next != nextColor_) {
        nextColor_ = next;
        Q_EMIT nextColorChanged();
    }
}

void MarkerController::refresh() {
    QVariantList next;
    if (const core::Sequence* seq = projectController_.activeSequence()) {
        for (const core::TimelineMarker& m : seq->markers) {
            const auto color = std::min<std::size_t>(static_cast<std::size_t>(m.color), kColors.size() - 1U);
            next.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(m.id.value())},
                                       {QStringLiteral("seconds"), m.time.toSecondsDouble()},
                                       {QStringLiteral("name"), QString::fromStdString(m.name)},
                                       {QStringLiteral("note"), QString::fromStdString(m.note)},
                                       {QStringLiteral("colorIndex"), static_cast<int>(color)},
                                       {QStringLiteral("color"), QString::fromLatin1(kColors[color])}});
        }
    }
    if (next != markers_) {
        markers_ = std::move(next);
        Q_EMIT markersChanged();
    }
}

core::RationalTime MarkerController::frameAt(double seconds) const {
    const core::Sequence* seq = projectController_.activeSequence();
    const core::Rational fps = seq != nullptr ? seq->frameRate : core::kRate30;
    if (seconds < 0.0) {
        return playbackController_.currentTime().rescaledTo(fps, core::RoundingMode::Floor);
    }
    return core::RationalTime{std::llround(seconds * fps.toDouble()), fps};
}

bool MarkerController::run(const char* description, core::EditMarkersCommand::Edit edit) {
    return projectController_.executeCommand(std::make_unique<core::EditMarkersCommand>(
        projectController_.activeSequenceId(), description, std::move(edit)));
}

QString MarkerController::add(double seconds) {
    const core::RationalTime time = frameAt(seconds);
    if (const core::Sequence* seq = projectController_.activeSequence()) {
        for (const core::TimelineMarker& m : seq->markers) {
            if (m.time == time) {
                return QString::fromStdString(m.id.value());
            }
        }
    }
    const auto id = std::make_shared<core::MarkerId>();
    const bool added = run("Add Marker", [=, color = static_cast<core::MarkerColor>(nextColor_)](
                                             core::Sequence& seq) -> core::Result<void> {
        const auto done = core::addMarker(seq, time, color);
        if (!done) {
            return core::Err(done.error().code, done.error().message);
        }
        *id = done.value();
        return {};
    });
    return added ? QString::fromStdString(id->value()) : QString();
}

bool MarkerController::move(const QString& id, double seconds) {
    const core::RationalTime time = frameAt(std::max(0.0, seconds));
    return run("Move Marker", [marker = core::MarkerId{id.toStdString()}, time](core::Sequence& seq) {
        return core::moveMarker(seq, marker, time);
    });
}

bool MarkerController::edit(const QString& id, const QString& name, const QString& note, int colorIndex) {
    const auto color = static_cast<core::MarkerColor>(std::clamp(colorIndex, 0, static_cast<int>(kColors.size()) - 1));
    const core::MarkerId wanted{id.toStdString()};
    const std::string newName = name.trimmed().left(120).toStdString();
    const std::string newNote = note.trimmed().left(2000).toStdString();
    if (const core::Sequence* seq = projectController_.activeSequence()) {
        for (const core::TimelineMarker& m : seq->markers) {
            if (m.id == wanted && m.name == newName && m.note == newNote && m.color == color) {
                return true; // Nothing to undo
            }
        }
    }
    setNextColor(colorIndex);
    return run("Edit Marker", [=](core::Sequence& seq) -> core::Result<void> {
        core::TimelineMarker* m = core::findMarker(seq, wanted);
        if (m == nullptr) {
            return core::Err(core::ErrorCode::NotFound, "This marker is gone");
        }
        m->name = newName;
        m->note = newNote;
        m->color = color;
        return {};
    });
}

bool MarkerController::remove(const QString& id) {
    return run("Delete Marker", [marker = core::MarkerId{id.toStdString()}](core::Sequence& seq) {
        return core::removeMarker(seq, marker);
    });
}

bool MarkerController::removeAll() {
    return count() > 0 && run("Delete All Markers", [](core::Sequence& seq) -> core::Result<void> {
               seq.markers.clear();
               return {};
           });
}

bool MarkerController::goToNext() {
    const core::Sequence* seq = projectController_.activeSequence();
    const core::TimelineMarker* m = seq != nullptr ? core::nextMarker(*seq, frameAt(-1.0)) : nullptr;
    if (m != nullptr) {
        playbackController_.seekTime(m->time);
    }
    return m != nullptr;
}

bool MarkerController::goToPrevious() {
    const core::Sequence* seq = projectController_.activeSequence();
    const core::TimelineMarker* m = seq != nullptr ? core::previousMarker(*seq, frameAt(-1.0)) : nullptr;
    if (m != nullptr) {
        playbackController_.seekTime(m->time);
    }
    return m != nullptr;
}

} // namespace cutpro::app
