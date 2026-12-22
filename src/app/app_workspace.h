#pragma once

#include "controllers/export_controller.h"
#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"
#include "viewmodels/inspector_model.h"
#include "viewmodels/media_bin_model.h"

#include <QObject>

#include <filesystem>

namespace cutpro::app {

// Top-level coordinator owning all CutPro desktop controllers and viewmodels in
// deterministic construction & teardown order (shared by `cutpro_app` QML UI and
// headless `cutpro_app_tests`).
class AppWorkspace : public QObject {
    Q_OBJECT

    Q_PROPERTY(cutpro::app::ProjectController* project READ project CONSTANT)
    Q_PROPERTY(cutpro::app::MediaBinModel* mediaBin READ mediaBin CONSTANT)
    Q_PROPERTY(cutpro::app::PlaybackController* playback READ playback CONSTANT)
    Q_PROPERTY(cutpro::app::TimelineController* timeline READ timeline CONSTANT)
    Q_PROPERTY(cutpro::app::InspectorModel* inspector READ inspector CONSTANT)
    Q_PROPERTY(cutpro::app::ExportController* exporter READ exporter CONSTANT)

public:
    explicit AppWorkspace(std::filesystem::path appDataRoot = {}, QObject* parent = nullptr);
    ~AppWorkspace() override;

    [[nodiscard]] ProjectController* project() noexcept { return &projectController_; }
    [[nodiscard]] MediaBinModel* mediaBin() noexcept { return &mediaBinModel_; }
    [[nodiscard]] PlaybackController* playback() noexcept { return &playbackController_; }
    [[nodiscard]] TimelineController* timeline() noexcept { return &timelineController_; }
    [[nodiscard]] InspectorModel* inspector() noexcept { return &inspectorModel_; }
    [[nodiscard]] ExportController* exporter() noexcept { return &exportController_; }

    // Stops all background audio, decode, export, proxy, and autosave threads cleanly before exit.
    void shutdown();

private:
    ProjectController projectController_;
    MediaBinModel mediaBinModel_;
    PlaybackController playbackController_;
    TimelineController timelineController_;
    InspectorModel inspectorModel_;
    ExportController exportController_;
    bool shutDown_ = false;
};

} // namespace cutpro::app
