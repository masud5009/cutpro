#include "app_workspace.h"

#include <utility>

namespace cutpro::app {

AppWorkspace::AppWorkspace(std::filesystem::path appDataRoot, QObject* parent)
    : QObject(parent),
      projectController_(std::move(appDataRoot)),
      mediaBinModel_(projectController_),
      playbackController_(projectController_, mediaBinModel_),
      timelineController_(
          projectController_,
          mediaBinModel_,
          [this]() { return playbackController_.currentTime(); }),
      inspectorModel_(
          projectController_,
          timelineController_,
          [this]() { return playbackController_.currentTime(); },
          [this](const core::RationalTime& t) { playbackController_.seekTime(t); }),
      keyframeGraphModel_(projectController_, timelineController_, playbackController_),
      exportController_(projectController_, playbackController_),
      templateController_(projectController_, mediaBinModel_),
      captionController_(projectController_, playbackController_, timelineController_),
      bgRemovalController_(projectController_, playbackController_, timelineController_) {
    playbackController_.setAlphaMatteCache(bgRemovalController_.matteCache());
    timelineController_.setTrimMonitorSink(
        [this](const std::optional<core::TrimMonitorState>& st) {
            if (st.has_value() && st->active) {
                playbackController_.setTrimMonitorState(*st);
            } else {
                playbackController_.clearTrimMonitorState();
            }
        });
    connect(&playbackController_,
            &PlaybackController::playheadChanged,
            &timelineController_,
            &TimelineController::freezeAvailabilityChanged);
    connect(&playbackController_,
            &PlaybackController::playheadChanged,
            &inspectorModel_,
            &InspectorModel::notifyPlayheadMoved);
}

AppWorkspace::~AppWorkspace() {
    shutdown();
}

void AppWorkspace::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    bgRemovalController_.shutdown();
    captionController_.shutdown();
    exportController_.shutdown();
    playbackController_.shutdown();
}

} // namespace cutpro::app
