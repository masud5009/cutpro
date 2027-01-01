#pragma once

#include "controllers/audio_mixer_controller.h"
#include "controllers/audio_studio_controller.h"
#include "controllers/background_removal_controller.h"
#include "controllers/caption_controller.h"
#include "controllers/clip_tools_controller.h"
#include "controllers/color_match_controller.h"
#include "controllers/color_preset_controller.h"
#include "controllers/convert_controller.h"
#include "controllers/export_controller.h"
#include "controllers/export_queue_controller.h"
#include "controllers/favorites_controller.h"
#include "controllers/font_controller.h"
#include "controllers/image_studio_controller.h"
#include "controllers/library_controller.h"
#include "controllers/marker_controller.h"
#include "controllers/mask_controller.h"
#include "controllers/multicam_controller.h"
#include "controllers/source_controller.h"
#include "controllers/performance_controller.h"
#include "controllers/playback_controller.h"
#include "controllers/preview_render_controller.h"
#include "controllers/preview_window_controller.h"
#include "controllers/project_controller.h"
#include "controllers/project_files_controller.h"
#include "controllers/filmstrip_provider.h"
#include "controllers/recent_projects_controller.h"
#include "controllers/scopes_controller.h"
#include "controllers/share_controller.h"
#include "controllers/shortcut_controller.h"
#include "controllers/speech_controller.h"
#include "controllers/template_controller.h"
#include "controllers/text_preset_controller.h"
#include "controllers/timeline_controller.h"
#include "controllers/timeline_exchange_controller.h"
#include "controllers/transition_preset_controller.h"
#include "controllers/upscale_controller.h"
#include "controllers/vfx_controller.h"
#include "controllers/video_tools_controller.h"
#include "viewmodels/inspector_model.h"
#include "viewmodels/keyframe_graph_model.h"
#include "viewmodels/media_bin_model.h"
#include "viewmodels/media_browser_model.h"

#include <QObject>

#include <filesystem>
#include <thread>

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
    Q_PROPERTY(cutpro::app::KeyframeGraphModel* keyframeGraph READ keyframeGraph CONSTANT)
    Q_PROPERTY(cutpro::app::ExportController* exporter READ exporter CONSTANT)
    Q_PROPERTY(cutpro::app::ExportQueueController* exportQueue READ exportQueue CONSTANT)
    Q_PROPERTY(cutpro::app::ConvertController* converter READ converter CONSTANT)
    Q_PROPERTY(cutpro::app::UpscaleController* upscaler READ upscaler CONSTANT)
    Q_PROPERTY(cutpro::app::ShareController* sharing READ sharing CONSTANT)
    Q_PROPERTY(cutpro::app::TemplateController* templates READ templates CONSTANT)
    Q_PROPERTY(cutpro::app::TransitionPresetController* transitionPresets READ transitionPresets CONSTANT)
    Q_PROPERTY(cutpro::app::TextPresetController* textPresets READ textPresets CONSTANT)
    Q_PROPERTY(cutpro::app::ColorPresetController* colorPresets READ colorPresets CONSTANT)
    Q_PROPERTY(cutpro::app::ColorMatchController* colorMatch READ colorMatch CONSTANT)
    Q_PROPERTY(cutpro::app::FontController* fonts READ fonts CONSTANT)
    Q_PROPERTY(cutpro::app::CaptionController* captions READ captions CONSTANT)
    Q_PROPERTY(cutpro::app::BackgroundRemovalController* bgRemoval READ bgRemoval CONSTANT)
    Q_PROPERTY(cutpro::app::MaskController* masks READ masks CONSTANT)
    Q_PROPERTY(cutpro::app::VfxController* vfx READ vfx CONSTANT)
    Q_PROPERTY(cutpro::app::VideoToolsController* videoTools READ videoTools CONSTANT)
    Q_PROPERTY(cutpro::app::AudioMixerController* audioMixer READ audioMixer CONSTANT)
    Q_PROPERTY(cutpro::app::AudioStudioController* audioStudio READ audioStudio CONSTANT)
    Q_PROPERTY(cutpro::app::SpeechController* speech READ speech CONSTANT)
    Q_PROPERTY(cutpro::app::ImageStudioController* images READ images CONSTANT)
    Q_PROPERTY(cutpro::app::LibraryController* library READ library CONSTANT)
    Q_PROPERTY(cutpro::app::ScopesController* scopes READ scopes CONSTANT)
    Q_PROPERTY(cutpro::app::ClipToolsController* clipTools READ clipTools CONSTANT)
    Q_PROPERTY(cutpro::app::MarkerController* markers READ markers CONSTANT)
    Q_PROPERTY(cutpro::app::MulticamController* multicam READ multicam CONSTANT)
    Q_PROPERTY(cutpro::app::SourceController* source READ source CONSTANT)
    Q_PROPERTY(cutpro::app::ShortcutController* shortcuts READ shortcuts CONSTANT)
    Q_PROPERTY(cutpro::app::FavoritesController* favorites READ favorites CONSTANT)
    Q_PROPERTY(cutpro::app::PerformanceController* performance READ performance CONSTANT)
    Q_PROPERTY(cutpro::app::PreviewRenderController* renders READ renders CONSTANT)
    Q_PROPERTY(cutpro::app::PreviewWindowController* previewWindow READ previewWindow CONSTANT)
    Q_PROPERTY(cutpro::app::MediaBrowserModel* mediaBrowser READ mediaBrowser CONSTANT)
    Q_PROPERTY(cutpro::app::ProjectFilesController* files READ files CONSTANT)
    Q_PROPERTY(cutpro::app::RecentProjectsController* recentProjects READ recentProjects CONSTANT)
    Q_PROPERTY(cutpro::app::TimelineExchangeController* timelineExchange READ timelineExchange CONSTANT)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(QString ffmpegVersion READ ffmpegVersion CONSTANT)
    Q_PROPERTY(QString ffmpegLicense READ ffmpegLicense CONSTANT)
    Q_PROPERTY(QString ffmpegConfiguration READ ffmpegConfiguration CONSTANT)

public:
    explicit AppWorkspace(std::filesystem::path appDataRoot = {}, QObject* parent = nullptr);
    ~AppWorkspace() override;

    [[nodiscard]] ProjectController* project() noexcept { return &projectController_; }
    [[nodiscard]] MediaBinModel* mediaBin() noexcept { return &mediaBinModel_; }
    [[nodiscard]] PlaybackController* playback() noexcept { return &playbackController_; }
    [[nodiscard]] TimelineController* timeline() noexcept { return &timelineController_; }
    [[nodiscard]] InspectorModel* inspector() noexcept { return &inspectorModel_; }
    [[nodiscard]] KeyframeGraphModel* keyframeGraph() noexcept { return &keyframeGraphModel_; }
    [[nodiscard]] ExportController* exporter() noexcept { return &exportController_; }
    [[nodiscard]] ExportQueueController* exportQueue() noexcept { return &exportQueueController_; }
    [[nodiscard]] ConvertController* converter() noexcept { return &convertController_; }
    [[nodiscard]] UpscaleController* upscaler() noexcept { return &upscaleController_; }
    [[nodiscard]] ShareController* sharing() noexcept { return &shareController_; }
    [[nodiscard]] TemplateController* templates() noexcept { return &templateController_; }
    [[nodiscard]] TransitionPresetController* transitionPresets() noexcept {
        return &transitionPresetController_;
    }
    [[nodiscard]] TextPresetController* textPresets() noexcept { return &textPresetController_; }
    [[nodiscard]] ColorPresetController* colorPresets() noexcept { return &colorPresetController_; }
    [[nodiscard]] ColorMatchController* colorMatch() noexcept { return &colorMatchController_; }
    [[nodiscard]] FontController* fonts() noexcept { return &fontController_; }
    [[nodiscard]] CaptionController* captions() noexcept { return &captionController_; }
    [[nodiscard]] BackgroundRemovalController* bgRemoval() noexcept {
        return &bgRemovalController_;
    }
    [[nodiscard]] MaskController* masks() noexcept { return &maskController_; }
    [[nodiscard]] VfxController* vfx() noexcept { return &vfxController_; }
    [[nodiscard]] VideoToolsController* videoTools() noexcept { return &videoToolsController_; }
    [[nodiscard]] AudioMixerController* audioMixer() noexcept { return &audioMixerController_; }
    [[nodiscard]] AudioStudioController* audioStudio() noexcept { return &audioStudioController_; }
    [[nodiscard]] SpeechController* speech() noexcept { return &speechController_; }
    [[nodiscard]] ImageStudioController* images() noexcept { return &imageStudioController_; }
    [[nodiscard]] LibraryController* library() noexcept { return &libraryController_; }
    [[nodiscard]] ScopesController* scopes() noexcept { return &scopesController_; }
    [[nodiscard]] ClipToolsController* clipTools() noexcept { return &clipToolsController_; }
    [[nodiscard]] MarkerController* markers() noexcept { return &markerController_; }
    [[nodiscard]] MulticamController* multicam() noexcept { return &multicamController_; }
    [[nodiscard]] SourceController* source() noexcept { return &sourceController_; }
    [[nodiscard]] ShortcutController* shortcuts() noexcept { return &shortcutController_; }
    [[nodiscard]] FavoritesController* favorites() noexcept { return &favoritesController_; }
    [[nodiscard]] PerformanceController* performance() noexcept { return &performanceController_; }
    [[nodiscard]] PreviewRenderController* renders() noexcept { return &previewRenderController_; }
    [[nodiscard]] PreviewWindowController* previewWindow() noexcept { return &previewWindowController_; }
    [[nodiscard]] MediaBrowserModel* mediaBrowser() noexcept { return &mediaBrowserModel_; }
    [[nodiscard]] ProjectFilesController* files() noexcept { return &projectFilesController_; }
    [[nodiscard]] FilmstripProvider* filmstrip() noexcept { return &filmstripProvider_; }
    [[nodiscard]] RecentProjectsController* recentProjects() noexcept {
        return &recentProjectsController_;
    }
    [[nodiscard]] TimelineExchangeController* timelineExchange() noexcept {
        return &timelineExchangeController_;
    }

    [[nodiscard]] QString appVersion() const;
    [[nodiscard]] QString ffmpegVersion() const;
    [[nodiscard]] QString ffmpegLicense() const;
    [[nodiscard]] QString ffmpegConfiguration() const;

    // Stops all background audio, decode, export, proxy, and autosave threads cleanly before exit.
    void shutdown();

private:
    ProjectController projectController_;
    MediaBinModel mediaBinModel_;
    PlaybackController playbackController_;
    TimelineController timelineController_;
    InspectorModel inspectorModel_;
    KeyframeGraphModel keyframeGraphModel_;
    ExportController exportController_;
    ConvertController convertController_;
    ShareController shareController_;
    TemplateController templateController_;
    TransitionPresetController transitionPresetController_;
    TextPresetController textPresetController_;
    ColorPresetController colorPresetController_;
    ColorMatchController colorMatchController_;
    FontController fontController_;
    CaptionController captionController_;
    BackgroundRemovalController bgRemovalController_;
    MaskController maskController_;
    VfxController vfxController_;
    VideoToolsController videoToolsController_;
    AudioMixerController audioMixerController_;
    AudioStudioController audioStudioController_;
    SpeechController speechController_;
    ImageStudioController imageStudioController_;
    LibraryController libraryController_;
    ScopesController scopesController_;
    ClipToolsController clipToolsController_;
    MarkerController markerController_;
    MulticamController multicamController_;
    SourceController sourceController_;
    ShortcutController shortcutController_;
    FavoritesController favoritesController_;
    PerformanceController performanceController_;
    ExportQueueController exportQueueController_;
    PreviewRenderController previewRenderController_;
    PreviewWindowController previewWindowController_;
    MediaBrowserModel mediaBrowserModel_;
    ProjectFilesController projectFilesController_;
    FilmstripProvider filmstripProvider_;
    RecentProjectsController recentProjectsController_;
    TimelineExchangeController timelineExchangeController_;
    UpscaleController upscaleController_;
    std::jthread legacyMigrationThread_;
    bool shutDown_ = false;
};

} // namespace cutpro::app
