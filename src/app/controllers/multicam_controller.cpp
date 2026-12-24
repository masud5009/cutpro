#include "controllers/multicam_controller.h"

#include <cutpro/audio/analysis/sound_sync.h>
#include <cutpro/audio/analysis/audio_file_tools.h>
#include <cutpro/core/timeline/audio_ops.h>

#include <QMetaObject>
#include <QStringList>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <utility>

namespace cutpro::app {

namespace {

const core::Rational kSyncRate{48000, 1};

[[nodiscard]] bool isCamera(const core::MediaAsset& a) {
    return a.kind != core::MediaKind::Image && a.video.has_value() && a.duration.value() > 0;
}
[[nodiscard]] bool isRecording(const core::MediaAsset& a) {
    return isCamera(a) || (a.audio.has_value() && a.duration.value() > 0);
}

[[nodiscard]] QString shortDuration(double seconds) {
    const int whole = static_cast<int>(std::floor(seconds));
    return QStringLiteral("%1:%2").arg(whole / 60).arg(whole % 60, 2, 10, QLatin1Char('0'));
}

} // namespace

MulticamController::MulticamController(ProjectController& projectController,
                                       MediaBinModel& mediaBinModel,
                                       PlaybackController& playbackController,
                                       TimelineController& timelineController,
                                       QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel),
      playbackController_(playbackController),
      timelineController_(timelineController) {
    worker_.setMaxThreadCount(1);
    connect(&projectController_, &ProjectController::snapshotPublished, this, &MulticamController::onProjectChanged);
    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        cancel();
        chosen_.clear();
        placed_.clear();
        soundSource_ = {};
        setViewOpen(false);
        Q_EMIT setupChanged();
    });
    connect(&mediaBinModel_, &MediaBinModel::countChanged, this, &MulticamController::setupChanged);
    connect(&playbackController_, &PlaybackController::playheadChanged, this, &MulticamController::refreshView);
}

MulticamController::~MulticamController() {
    shutdown();
}

void MulticamController::shutdown() {
    if (!shutDown_) {
        shutDown_ = true;
        jobStop_.request_stop();
        worker_.waitForDone();
    }
}

void MulticamController::setStatus(const QString& text, bool isError) {
    statusText_ = text;
    statusIsError_ = isError;
    Q_EMIT statusChanged();
}

// ---- Setup ------------------------------------------------------------------------------------

const core::MediaAsset* MulticamController::asset(const core::AssetId& id) const {
    const auto& assets = projectController_.project().assets;
    const auto it = assets.find(id);
    return it != assets.end() ? &it->second : nullptr;
}

std::vector<core::AssetId> MulticamController::chosenInOrder() const {
    // On the timeline, the clip that starts first is camera 1. The rest follows the media list.
    std::vector<core::AssetId> out;
    const auto add = [&](const core::AssetId& id) {
        if (chosen_.contains(id) && asset(id) != nullptr && std::find(out.begin(), out.end(), id) == out.end()) {
            out.push_back(id);
        }
    };
    for (const PlacedClip& p : placed_) {
        add(p.asset);
    }
    for (const core::AssetId& id : mediaBinModel_.assetIds()) {
        add(id);
    }
    return out;
}

void MulticamController::prepare() {
    if (busy_) {
        return;
    }
    chosen_.clear();
    placed_.clear();
    soundSource_ = {};
    insertAt_ = playbackController_.currentTime();
    if (const core::Sequence* seq = projectController_.activeSequence()) {
        const QStringList selected = timelineController_.selectedClipIds();
        for (const core::Track& t : seq->tracks) {
            for (const core::Clip& c : t.clips) {
                const auto* source = std::get_if<core::MediaClipSource>(&c.source);
                const core::MediaAsset* media = source != nullptr ? asset(source->assetId) : nullptr;
                if (media == nullptr || !isRecording(*media) || t.locked ||
                    !selected.contains(QString::fromStdString(c.id.value()))) {
                    continue;
                }
                const double span = c.timeRemap.effectiveSourceSpan(c.duration).toSecondsDouble();
                placed_.push_back({c.id, source->assetId,
                                   c.timelineStart.toSecondsDouble() - c.sourceIn.toSecondsDouble(),
                                   !c.timeRemap.reverse && !c.timeRemap.isFreezeFrame() &&
                                       std::abs(span - c.duration.toSecondsDouble()) < 0.02});
                chosen_.insert(source->assetId);
            }
        }
        std::stable_sort(placed_.begin(), placed_.end(),
                         [](const PlacedClip& a, const PlacedClip& b) { return a.startsAt < b.startsAt; });
    }
    if (chosenCameras() < 2) {
        // One clip is selected most of the time, and it does not mean that it should be replaced
        placed_.clear();
        chosen_.clear();
    }
    syncMode_ = 0;
    setStatus({}, false);
    Q_EMIT setupChanged();
}

void MulticamController::choose(const QString& assetId, bool chosen) {
    const core::AssetId id{assetId.toStdString()};
    const core::MediaAsset* media = asset(id);
    if (media == nullptr || !isRecording(*media)) {
        return;
    }
    if (!chosen) {
        chosen_.erase(id);
    } else if (chosen_.size() < core::MulticamGroup::kMaxAngles) {
        chosen_.insert(id);
    } else {
        setStatus(QStringLiteral("Up to %1 recordings can be used").arg(core::MulticamGroup::kMaxAngles), true);
    }
    if (syncMode_ == 2 && !canUseTimeline()) {
        syncMode_ = 0;
    }
    Q_EMIT setupChanged();
}

QVariantList MulticamController::recordings() const {
    QVariantList out;
    for (const core::AssetId& id : mediaBinModel_.assetIds()) {
        const core::MediaAsset* a = asset(id);
        if (a == nullptr || !isRecording(*a) || a->filePath.empty()) {
            continue;
        }
        out.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(id.value())},
                                  {QStringLiteral("name"), QString::fromStdString(a->name)},
                                  {QStringLiteral("durationText"), shortDuration(a->duration.toSecondsDouble())},
                                  {QStringLiteral("isCamera"), isCamera(*a)},
                                  {QStringLiteral("hasSound"), a->audio.has_value()},
                                  {QStringLiteral("isChosen"), chosen_.contains(id)},
                                  {QStringLiteral("thumbnailUrl"), mediaBinModel_.thumbnailUrlForAsset(id.value())}});
    }
    return out;
}

int MulticamController::chosenCameras() const {
    return static_cast<int>(std::count_if(chosen_.begin(), chosen_.end(), [&](const core::AssetId& id) {
        const core::MediaAsset* a = asset(id);
        return a != nullptr && isCamera(*a);
    }));
}

void MulticamController::setSyncMode(int mode) {
    const int next = std::clamp(mode, 0, 2);
    if (next != syncMode_ && (next != 2 || canUseTimeline())) {
        syncMode_ = next;
        Q_EMIT setupChanged();
    }
}

bool MulticamController::canUseTimeline() const {
    return chosen_.size() >= 2 && std::all_of(chosen_.begin(), chosen_.end(), [&](const core::AssetId& id) {
               return std::any_of(placed_.begin(), placed_.end(),
                                  [&](const PlacedClip& p) { return p.asset == id && p.usable; });
           });
}

QString MulticamController::soundSourceId() const {
    if (chosen_.contains(soundSource_)) {
        return QString::fromStdString(soundSource_.value());
    }
    // A separate recorder was brought for its better sound
    const core::AssetId* first = nullptr;
    const std::vector<core::AssetId> order = chosenInOrder();
    for (const core::AssetId& id : order) {
        const core::MediaAsset& a = *asset(id);
        if (a.audio.has_value() && !isCamera(a)) {
            return QString::fromStdString(id.value());
        }
        if (first == nullptr && a.audio.has_value()) {
            first = &id;
        }
    }
    return first != nullptr ? QString::fromStdString(first->value()) : QString();
}

void MulticamController::setSoundSourceId(const QString& assetId) {
    const core::AssetId id{assetId.toStdString()};
    const core::MediaAsset* a = asset(id);
    if (a != nullptr && a->audio.has_value() && chosen_.contains(id) && soundSource_ != id) {
        soundSource_ = id;
        Q_EMIT setupChanged();
    }
}

std::vector<core::ClipId> MulticamController::clipsToReplace() const {
    std::vector<core::ClipId> out;
    for (const PlacedClip& p : placed_) {
        if (chosen_.contains(p.asset)) {
            out.push_back(p.clip);
        }
    }
    return out;
}

bool MulticamController::create() {
    if (!canCreate() || shutDown_) {
        return false;
    }
    const std::vector<core::AssetId> recordings = chosenInOrder();
    if (syncMode_ != 0) {
        std::vector<std::optional<double>> starts;
        for (const core::AssetId& id : recordings) {
            const auto placed = std::find_if(placed_.begin(), placed_.end(),
                                             [&](const PlacedClip& p) { return p.asset == id && p.usable; });
            starts.emplace_back(syncMode_ == 2 && placed != placed_.end() ? placed->startsAt : 0.0);
        }
        return place(std::move(starts), recordings);
    }

    struct Input {
        std::filesystem::path file;
        double seconds = 0.0;
        bool hasSound = false;
        QString name;
    };
    std::vector<Input> inputs;
    for (const core::AssetId& id : recordings) {
        const core::MediaAsset& a = *asset(id);
        inputs.push_back({a.filePath, a.duration.toSecondsDouble(), a.audio.has_value(), QString::fromStdString(a.name)});
    }
    busy_ = true;
    jobStop_ = std::stop_source();
    setStatus(QStringLiteral("Listening to the recordings..."), false);
    Q_EMIT setupChanged();
    // `this` outlives the job: the destructor waits for the worker, and Qt drops a queued call to a
    // destroyed receiver.
    worker_.start([this, inputs = std::move(inputs), recordings, stop = jobStop_.get_token()] {
        std::vector<audio::SoundPrint> prints(inputs.size());
        for (std::size_t i = 0; i < inputs.size() && !stop.stop_requested(); ++i) {
            QMetaObject::invokeMethod(
                this,
                [this, stop, text = QStringLiteral("Listening to %1 (%2 of %3)...")
                                        .arg(inputs[i].name)
                                        .arg(i + 1)
                                        .arg(inputs.size())] {
                    if (!stop.stop_requested()) {
                        setStatus(text, false);
                    }
                },
                Qt::QueuedConnection);
            if (inputs[i].hasSound) {
                // A recording that cannot be read is reported like one without a match
                if (auto print = audio::makeSoundPrint(inputs[i].file, inputs[i].seconds, stop)) {
                    prints[i] = std::move(print.value());
                }
            }
        }
        std::vector<std::optional<double>> starts;
        if (!stop.stop_requested()) {
            starts = audio::alignBySound(prints, stop);
        }
        QMetaObject::invokeMethod(
            this,
            [this, starts = std::move(starts), recordings, stop]() mutable {
                busy_ = false;
                if (stop.stop_requested()) {
                    setStatus(QStringLiteral("Cancelled"), false);
                } else if (std::count_if(starts.begin(), starts.end(), [](const auto& s) { return s.has_value(); }) < 2) {
                    setStatus(QStringLiteral("These recordings have no sound in common. Choose another way to line them up."), true);
                } else {
                    (void)place(std::move(starts), recordings);
                }
                Q_EMIT setupChanged();
            },
            Qt::QueuedConnection);
    });
    return true;
}

void MulticamController::cancel() {
    if (busy_) {
        jobStop_.request_stop();
    }
}

bool MulticamController::place(std::vector<std::optional<double>> starts, const std::vector<core::AssetId>& recordings) {
    // A recording without a match starts with camera 1
    const double fallback = starts.front().value_or(0.0);
    QStringList unmatched;
    core::CreateMulticamRequest request;
    const QString sound = soundSourceId();
    for (std::size_t i = 0; i < recordings.size(); ++i) {
        const core::MediaAsset* a = asset(recordings[i]);
        if (a == nullptr) {
            setStatus(QStringLiteral("A recording is no longer in the project"), true);
            return false;
        }
        if (!starts[i].has_value()) {
            unmatched << QString::fromStdString(a->name);
        }
        core::MulticamAngle angle;
        angle.assetId = recordings[i];
        angle.name = a->name;
        angle.syncStart = core::RationalTime{
            std::llround(starts[i].value_or(fallback) * kSyncRate.toDouble()), kSyncRate};
        if (QString::fromStdString(recordings[i].value()) == sound) {
            request.soundAngle = i;
        }
        request.angles.push_back(std::move(angle));
    }
    request.name = "Multicam " + std::to_string(projectController_.project().multicams.size() + 1U);
    request.timelineStart = insertAt_;
    request.replaces = clipsToReplace();

    const core::SequenceId seq = projectController_.activeSequenceId();
    const auto outcome = std::make_shared<core::CreateMulticamOutcome>();
    if (!projectController_.executeCommand(std::make_unique<core::EditTracksCommand>(
            seq, "Create Multicam Clip", [=](core::Project& p) -> core::Result<void> {
                auto done = core::createMulticam(p, seq, request);
                if (!done) {
                    return core::Err(done.error().code, done.error().message);
                }
                *outcome = std::move(done.value());
                return {};
            }))) {
        setStatus(projectController_.statusMessage(), true);
        return false;
    }
    placed_.clear();
    chosen_.clear();
    timelineController_.clearSelection();
    if (const core::Sequence* active = projectController_.activeSequence(); active != nullptr && !outcome->videoClips.empty()) {
        for (const core::Track& t : active->tracks) {
            for (const core::Clip& c : t.clips) {
                if (c.id == outcome->videoClips.front()) {
                    playbackController_.seekTime(c.timelineStart);
                }
            }
        }
    }
    setStatus(unmatched.isEmpty()
                  ? QString()
                  : QStringLiteral("No match was found for %1. It starts with camera 1; use the arrows of the camera view to move it.")
                        .arg(unmatched.join(QStringLiteral(", "))),
              !unmatched.isEmpty());
    projectController_.setStatusMessage(QStringLiteral("Multi-camera clip added"));
    setViewOpen(true);
    Q_EMIT setupChanged();
    Q_EMIT created();
    return true;
}

// ---- Camera view ------------------------------------------------------------------------------

void MulticamController::setViewOpen(bool open) {
    const bool next = open && hasMulticam();
    if (next != viewOpen_) {
        viewOpen_ = next;
        onProjectChanged();
        Q_EMIT viewChanged();
    }
}

void MulticamController::setSoundFollows(bool on) {
    if (on != soundFollows_) {
        soundFollows_ = on;
        Q_EMIT viewChanged();
    }
}

void MulticamController::onProjectChanged() {
    if (viewOpen_ && !hasMulticam()) { // Its creation was undone
        viewOpen_ = false;
    }
    monitorStale_ = true;
    refreshView();
    Q_EMIT setupChanged();
    Q_EMIT viewChanged();
}

void MulticamController::refreshView() {
    if (!viewOpen_) {
        if (!cameras_.isEmpty() || isOnClip_) {
            cameras_.clear();
            isOnClip_ = false;
            Q_EMIT viewChanged();
        }
        if (monitorSet_) {
            monitorSet_ = false;
            playbackController_.setMulticamMonitor(std::nullopt);
        }
        return;
    }
    const auto snapshot = projectController_.snapshotPublisher().acquire();
    const core::Project& project = projectController_.project();
    const auto at = snapshot ? core::multicamAt(*snapshot, project, playbackController_.currentTime()) : std::nullopt;
    // Between two clips the cameras of the last one stay
    core::MulticamId groupId = at.has_value() ? at->clip->multicam->groupId : shownGroup_;
    const core::MulticamGroup* group = core::findMulticam(project, groupId);
    if (group == nullptr) {
        group = &project.multicams.front();
        groupId = group->id;
    }

    if (groupId != shownGroup_ || monitorStale_ || !monitorSet_) {
        shownGroup_ = groupId;
        monitorStale_ = false;
        monitorSet_ = true;
        PlaybackController::MulticamMonitor monitor;
        monitor.group = *group;
        if (const core::Sequence* seq = projectController_.activeSequence()) {
            const core::Project grid = core::makeMulticamMonitor(project, *group, *seq);
            if (auto made = core::SequenceSnapshot::create(grid, *grid.activeSequenceId, snapshot ? snapshot->version() : 1)) {
                monitor.grid = std::move(made.value());
            }
        }
        playbackController_.setMulticamMonitor(std::move(monitor));
    }

    QVariantList next;
    const std::vector<std::uint32_t> order = core::multicamCameras(project, *group);
    for (std::size_t i = 0; i < order.size(); ++i) {
        const core::GridCell cell = core::multicamGridCell(i, order.size());
        next.push_back(QVariantMap{
            {QStringLiteral("angle"), static_cast<int>(order[i])},
            {QStringLiteral("number"), static_cast<int>(i) + 1},
            {QStringLiteral("name"), QString::fromStdString(group->angles[order[i]].name)},
            {QStringLiteral("covered"), at.has_value() && core::angleCovers(project, *group, order[i], at->groupTime)},
            {QStringLiteral("isCurrent"), at.has_value() && at->clip->multicam->angle == order[i]},
            {QStringLiteral("x"), cell.x},
            {QStringLiteral("y"), cell.y},
            {QStringLiteral("size"), cell.size}});
    }
    if (next != cameras_ || isOnClip_ != at.has_value()) {
        cameras_ = std::move(next);
        isOnClip_ = at.has_value();
        Q_EMIT viewChanged();
    }
}

bool MulticamController::switchTo(int number, bool cut) {
    const auto snapshot = projectController_.snapshotPublisher().acquire();
    const core::Project& project = projectController_.project();
    const core::RationalTime now = playbackController_.currentTime();
    const auto at = snapshot ? core::multicamAt(*snapshot, project, now) : std::nullopt;
    if (!at.has_value()) {
        projectController_.setStatusMessage(QStringLiteral("Move the playhead onto a multi-camera clip first"));
        return false;
    }
    const core::MulticamGroup* group = core::findMulticam(project, at->clip->multicam->groupId);
    const std::vector<std::uint32_t> order = core::multicamCameras(project, *group);
    if (number < 1 || number > static_cast<int>(order.size())) {
        return false;
    }
    const std::uint32_t angle = order[static_cast<std::size_t>(number - 1)];
    if (angle == at->clip->multicam->angle) {
        return true; // Already on it
    }
    const core::SequenceId seq = projectController_.activeSequenceId();
    const bool done = projectController_.executeCommand(std::make_unique<core::EditTracksCommand>(
        seq, "Camera " + std::to_string(number),
        [=, clip = at->clip->id, options = core::SwitchAngleOptions{cut, soundFollows_}](
            core::Project& p) -> core::Result<void> {
            const auto switched = core::switchAngle(p, seq, clip, now, angle, options);
            return switched ? core::Result<void>{} : core::Err(switched.error().code, switched.error().message);
        }));
    if (done) {
        projectController_.setStatusMessage(QStringLiteral("Camera %1").arg(number));
    }
    return done;
}

bool MulticamController::nudge(int number, int frames) {
    const core::MulticamGroup* group = core::findMulticam(projectController_.project(), shownGroup_);
    if (group == nullptr || frames == 0) {
        return false;
    }
    const std::vector<std::uint32_t> order = core::multicamCameras(projectController_.project(), *group);
    if (number < 1 || number > static_cast<int>(order.size())) {
        return false;
    }
    const core::SequenceId seq = projectController_.activeSequenceId();
    return projectController_.executeCommand(std::make_unique<core::EditTracksCommand>(
        seq, "Move Camera " + std::to_string(number),
        [=, id = group->id, angle = order[static_cast<std::size_t>(number - 1)]](core::Project& p) {
            return core::nudgeAngle(p, seq, id, angle, frames);
        }));
}

} // namespace cutpro::app
