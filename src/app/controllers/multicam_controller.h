#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/core/timeline/multicam_ops.h>

#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QVariantList>

#include <map>
#include <optional>
#include <set>
#include <stop_token>
#include <vector>

namespace cutpro::app {

// Multi-camera editing: lines up recordings of the same event, shows all cameras next to the
// program picture and cuts between them.
class MulticamController : public QObject {
    Q_OBJECT

    // Setup. Recordings of the project: `{id, name, durationText, isCamera, hasSound, isChosen, thumbnailUrl}`
    Q_PROPERTY(QVariantList recordings READ recordings NOTIFY setupChanged)
    Q_PROPERTY(int chosenCameras READ chosenCameras NOTIFY setupChanged)
    // 0 by their sound, 1 all started together, 2 as they lie on the timeline
    Q_PROPERTY(int syncMode READ syncMode WRITE setSyncMode NOTIFY setupChanged)
    Q_PROPERTY(bool canUseTimeline READ canUseTimeline NOTIFY setupChanged)
    Q_PROPERTY(QString soundSourceId READ soundSourceId WRITE setSoundSourceId NOTIFY setupChanged)
    Q_PROPERTY(bool replacesClips READ replacesClips NOTIFY setupChanged)
    Q_PROPERTY(bool canCreate READ canCreate NOTIFY setupChanged)

    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

    // Camera view
    Q_PROPERTY(bool hasMulticam READ hasMulticam NOTIFY viewChanged)
    Q_PROPERTY(bool viewOpen READ viewOpen WRITE setViewOpen NOTIFY viewChanged)
    // Whether the playhead is on a multi-camera clip
    Q_PROPERTY(bool isOnClip READ isOnClip NOTIFY viewChanged)
    // Cameras in the order of their numbers: `{angle, number, name, covered, isCurrent, x, y, size}`.
    // The place is given as fractions of the camera picture.
    Q_PROPERTY(QVariantList cameras READ cameras NOTIFY viewChanged)
    Q_PROPERTY(bool soundFollows READ soundFollows WRITE setSoundFollows NOTIFY viewChanged)

public:
    MulticamController(ProjectController& projectController,
                       MediaBinModel& mediaBinModel,
                       PlaybackController& playbackController,
                       TimelineController& timelineController,
                       QObject* parent = nullptr);
    ~MulticamController() override;

    [[nodiscard]] QVariantList recordings() const;
    [[nodiscard]] int chosenCameras() const;
    [[nodiscard]] int syncMode() const noexcept { return syncMode_; }
    void setSyncMode(int mode);
    [[nodiscard]] bool canUseTimeline() const;
    [[nodiscard]] QString soundSourceId() const;
    void setSoundSourceId(const QString& assetId);
    [[nodiscard]] bool replacesClips() const { return !clipsToReplace().empty(); }
    [[nodiscard]] bool canCreate() const { return !busy_ && chosenCameras() >= 2; }

    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] QString statusText() const { return statusText_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

    [[nodiscard]] bool hasMulticam() const { return !projectController_.project().multicams.empty(); }
    [[nodiscard]] bool viewOpen() const noexcept { return viewOpen_; }
    void setViewOpen(bool open);
    [[nodiscard]] bool isOnClip() const noexcept { return isOnClip_; }
    [[nodiscard]] QVariantList cameras() const { return cameras_; }
    [[nodiscard]] bool soundFollows() const noexcept { return soundFollows_; }
    void setSoundFollows(bool on);

    // Starts a new setup. The recordings of the selected timeline clips are chosen already.
    Q_INVOKABLE void prepare();
    Q_INVOKABLE void choose(const QString& assetId, bool chosen);
    // Matching by sound takes a moment; `created` tells when the clip is on the timeline.
    Q_INVOKABLE bool create();
    Q_INVOKABLE void cancel();

    // `number` counts from 1. The first shows the camera from the playhead on, the second in the
    // whole piece under the playhead.
    Q_INVOKABLE bool cutTo(int number) { return switchTo(number, true); }
    Q_INVOKABLE bool changeTo(int number) { return switchTo(number, false); }
    // Shows a camera some frames later, or earlier with a negative number.
    Q_INVOKABLE bool nudge(int number, int frames);

    void shutdown();

Q_SIGNALS:
    void setupChanged();
    void statusChanged();
    void viewChanged();
    void created();

private:
    // A selected timeline clip when the setup was opened
    struct PlacedClip {
        core::ClipId clip;
        core::AssetId asset;
        double startsAt = 0.0; // Where its recording starts on the timeline, in seconds
        bool usable = false;   // It plays at normal speed, so `startsAt` holds
    };

    [[nodiscard]] const core::MediaAsset* asset(const core::AssetId& id) const;
    [[nodiscard]] std::vector<core::AssetId> chosenInOrder() const;
    [[nodiscard]] std::vector<core::ClipId> clipsToReplace() const;
    bool place(std::vector<std::optional<double>> starts, const std::vector<core::AssetId>& recordings);
    bool switchTo(int number, bool cut);
    void setStatus(const QString& text, bool isError);
    void onProjectChanged();
    void refreshView();

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    PlaybackController& playbackController_;
    TimelineController& timelineController_;

    std::set<core::AssetId> chosen_;
    std::vector<PlacedClip> placed_;
    core::RationalTime insertAt_{0, core::kRate30};
    core::AssetId soundSource_; // Empty: picked by the app
    int syncMode_ = 0;

    bool busy_ = false;
    QString statusText_;
    bool statusIsError_ = false;

    bool viewOpen_ = false;
    bool soundFollows_ = false;
    bool isOnClip_ = false;
    core::MulticamId shownGroup_;
    bool monitorSet_ = false;
    bool monitorStale_ = true; // The pictures of the group may have changed
    QVariantList cameras_;

    std::stop_source jobStop_;
    bool shutDown_ = false;
    QThreadPool worker_; // Destroyed first, so no job outlives the members above
};

} // namespace cutpro::app
