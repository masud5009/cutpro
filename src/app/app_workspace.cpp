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
      inspectorModel_(projectController_, timelineController_),
      exportController_(projectController_, playbackController_) {}

AppWorkspace::~AppWorkspace() {
    shutdown();
}

void AppWorkspace::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    exportController_.shutdown();
    playbackController_.shutdown();
}

} // namespace cutpro::app
