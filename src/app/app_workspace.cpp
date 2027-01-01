#include "app_workspace.h"

#include <cutpro/ai/runtime/app_data_path.h>
#include <cutpro/core/version.h>
#include <cutpro/media/ffmpeg_info.h>

#include <QMetaObject>
#include <QPointer>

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
          [this](const core::RationalTime& t) { playbackController_.seekTime(t); },
          [this](const core::RationalTime& start, double seconds) {
              playbackController_.previewAnimationRange(start, seconds);
          }),
      keyframeGraphModel_(projectController_, timelineController_, playbackController_),
      exportController_(projectController_, playbackController_),
      templateController_(projectController_, mediaBinModel_),
      transitionPresetController_(projectController_, timelineController_),
      textPresetController_(projectController_, timelineController_, inspectorModel_),
      colorPresetController_(
          projectController_, timelineController_, [this]() { return playbackController_.currentTime(); }),
      colorMatchController_(projectController_, playbackController_, timelineController_),
      fontController_(projectController_),
      captionController_(projectController_, playbackController_, timelineController_),
      bgRemovalController_(projectController_, playbackController_, timelineController_),
      maskController_(projectController_, mediaBinModel_, playbackController_, timelineController_),
      vfxController_(projectController_, mediaBinModel_, playbackController_, timelineController_),
      videoToolsController_(projectController_, mediaBinModel_, playbackController_, timelineController_),
      audioMixerController_(projectController_, playbackController_),
      audioStudioController_(
          projectController_, mediaBinModel_, playbackController_, timelineController_),
      speechController_(
          projectController_, mediaBinModel_, playbackController_, captionController_),
      imageStudioController_(projectController_, mediaBinModel_, playbackController_, timelineController_, bgRemovalController_),
      libraryController_(
          projectController_,
          mediaBinModel_,
          templateController_,
          [this]() { return playbackController_.currentTime(); }),
      scopesController_(playbackController_),
      clipToolsController_(projectController_, mediaBinModel_, timelineController_),
      markerController_(projectController_, playbackController_),
      multicamController_(projectController_, mediaBinModel_, playbackController_, timelineController_),
      sourceController_(projectController_, mediaBinModel_, playbackController_, timelineController_),
      shortcutController_(projectController_.appDataRoot()),
      favoritesController_(projectController_.appDataRoot()),
      performanceController_(projectController_,
                             mediaBinModel_,
                             playbackController_,
                             bgRemovalController_.matteCache(),
                             videoToolsController_.objectRemovalCache()),
      exportQueueController_(projectController_, playbackController_, exportController_, performanceController_),
      previewRenderController_(projectController_, playbackController_, timelineController_),
      previewWindowController_(projectController_.appDataRoot()),
      mediaBrowserModel_(projectController_, mediaBinModel_),
      projectFilesController_(projectController_, mediaBinModel_, playbackController_, fontController_, imageStudioController_),
      recentProjectsController_(projectController_.appDataRoot()),
      timelineExchangeController_(projectController_, playbackController_, projectFilesController_),
      upscaleController_(projectController_, mediaBinModel_, playbackController_, timelineController_) {
    playbackController_.setAlphaMatteCache(bgRemovalController_.matteCache());
    playbackController_.setObjectRemovalCache(videoToolsController_.objectRemovalCache());
    exportController_.setAlphaMatteCache(bgRemovalController_.matteCache());
    exportController_.setObjectRemovalCache(videoToolsController_.objectRemovalCache());
    exportController_.setPathReservedCheck(
        [this](const std::filesystem::path& p) { return exportQueueController_.hasReservedPath(p); });
    // One of them at a time gets the encoder and the memory
    exportController_.setBusyCheck(
        [this]() { return convertController_.isConverting() || exportQueueController_.isWorking(); });
    convertController_.setBusyCheck(
        [this]() { return exportController_.isExporting() || exportQueueController_.isWorking(); });
    exportQueueController_.setBusyCheck(
        [this]() { return exportController_.isExporting() || convertController_.isConverting(); });
    previewRenderController_.setBusyCheck([this]() {
        return exportController_.isExporting() || exportQueueController_.isWorking() ||
               convertController_.isConverting();
    });
    connect(&exportController_, &ExportController::exportStateChanged, &previewRenderController_,
            &PreviewRenderController::busyMayHaveChanged);
    connect(&exportQueueController_, &ExportQueueController::stateChanged, &previewRenderController_,
            &PreviewRenderController::busyMayHaveChanged);
    connect(&convertController_, &ConvertController::stateChanged, &previewRenderController_,
            &PreviewRenderController::busyMayHaveChanged);
    connect(&exportController_, &ExportController::exportStateChanged, &exportQueueController_,
            &ExportQueueController::notifyExternalBusyChanged);
    connect(&convertController_, &ConvertController::stateChanged, &exportQueueController_,
            &ExportQueueController::notifyExternalBusyChanged);
    const auto makeRoom = [this]() {
        performanceController_.setMakingRoom(exportController_.isExporting() ||
                                             exportQueueController_.isWorking() ||
                                             convertController_.isConverting() ||
                                             previewRenderController_.working());
    };
    connect(&exportController_, &ExportController::exportStateChanged, this, makeRoom);
    connect(&exportQueueController_, &ExportQueueController::stateChanged, this, makeRoom);
    connect(&convertController_, &ConvertController::stateChanged, this, makeRoom);
    connect(&previewRenderController_, &PreviewRenderController::stateChanged, this, makeRoom);
    convertController_.setBeforeStart([this]() { playbackController_.pause(); });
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
    filmstripProvider_.syncFromProject(projectController_.project());
    connect(&projectController_, &ProjectController::projectReset, this, [this]() {
        filmstripProvider_.syncFromProject(projectController_.project());
    });
    connect(&projectController_, &ProjectController::projectMutated, this, [this]() {
        filmstripProvider_.syncFromProject(projectController_.project());
    });
    connect(&projectController_,
            &ProjectController::projectFileRecorded,
            this,
            [this](const QString& filePath,
                   const QString& name,
                   int width,
                   int height,
                   const QString& aspectLabel,
                   double durationSeconds) {
                recentProjectsController_.recordProjectWithSnapshot(
                    filePath,
                    name,
                    width,
                    height,
                    aspectLabel,
                    durationSeconds,
                    projectController_.snapshotPublisher().acquire());
            });
    connect(&timelineController_,
            &TimelineController::selectionChanged,
            this,
            [this]() { playbackController_.cancelAnimationPreview(true); });
    connect(&colorPresetController_, &ColorPresetController::previewsChanged, this, [this]() {
        libraryController_.setColorPresets(colorPresetController_.presetsForPreview());
    });
    // A newly loaded font can change titles that were drawn with a fallback
    connect(&fontController_, &FontController::familiesChanged, this, [this]() {
        playbackController_.requestFrameRefresh();
        inspectorModel_.notifyFontsChanged();
    });

    if (projectController_.usesDefaultAppDataRoot()) {
        const std::filesystem::path legacyRoot = ai::legacyAppDataRoot();
        const std::filesystem::path targetRoot = projectController_.appDataRoot();
        if (ai::isNestedLegacyTarget(legacyRoot, targetRoot)) {
            QPointer<AppWorkspace> self(this);
            legacyMigrationThread_ = std::jthread([self, legacyRoot, targetRoot](std::stop_token st) {
                const ai::LegacyMigrationResult migrated =
                    ai::migrateLegacyModels(legacyRoot, targetRoot, st);
                if (migrated.movedFiles > 0 && !st.stop_requested()) {
                    QMetaObject::invokeMethod(
                        self.data(),
                        [self]() {
                            if (!self || self->shutDown_) {
                                return;
                            }
                            self->captionController_.refreshModelStatus();
                            self->captionController_.refreshTranslationModels();
                            self->bgRemovalController_.refreshModelStatus();
                            self->imageStudioController_.refreshModels();
                            self->upscaleController_.refreshModelStatus();
                        },
                        Qt::QueuedConnection);
                }
            });
        }
    }
}

AppWorkspace::~AppWorkspace() {
    shutdown();
}

void AppWorkspace::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    if (legacyMigrationThread_.joinable()) {
        legacyMigrationThread_.request_stop();
        legacyMigrationThread_.join();
    }
    timelineExchangeController_.shutdown();
    upscaleController_.shutdown();
    recentProjectsController_.shutdown();
    filmstripProvider_.shutdown();
    projectFilesController_.shutdown();
    previewRenderController_.shutdown();
    previewWindowController_.shutdown();
    exportQueueController_.shutdown();
    performanceController_.shutdown();
    favoritesController_.shutdown();
    shortcutController_.shutdown();
    multicamController_.shutdown();
    scopesController_.shutdown();
    libraryController_.shutdown();
    imageStudioController_.shutdown();
    speechController_.shutdown();
    audioStudioController_.shutdown();
    audioMixerController_.shutdown();
    videoToolsController_.shutdown();
    vfxController_.shutdown();
    maskController_.shutdown();
    bgRemovalController_.shutdown();
    captionController_.shutdown();
    transitionPresetController_.shutdown();
    textPresetController_.shutdown();
    colorMatchController_.shutdown();
    colorPresetController_.shutdown();
    fontController_.shutdown();
    convertController_.shutdown();
    exportController_.shutdown();
    playbackController_.shutdown();
    timelineController_.shutdown();
}

QString AppWorkspace::appVersion() const {
    const std::string_view v = core::versionString();
    return QString::fromUtf8(v.data(), static_cast<qsizetype>(v.size()));
}

QString AppWorkspace::ffmpegVersion() const {
    return QString::fromStdString(media::ffmpegVersion());
}

QString AppWorkspace::ffmpegLicense() const {
    return QString::fromStdString(media::ffmpegLicense());
}

QString AppWorkspace::ffmpegConfiguration() const {
    return QString::fromStdString(media::ffmpegConfiguration());
}

} // namespace cutpro::app
