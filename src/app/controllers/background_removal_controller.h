#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"

#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/ai/runtime/onnx_session_factory.h>
#include <cutpro/ai/segmentation/alpha_matte_cache.h>
#include <cutpro/ai/segmentation/video_background_remover.h>

#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantList>

#include <filesystem>
#include <memory>

namespace cutpro::app {

// Studio AI Background Removal controller (`cutpro_app_logic`):
// - Orchestrates off-UI-thread `VideoBackgroundRemover` (`ONNX Runtime` + `DirectML` -> `CPU` fallback)
//   with strict ephemeral model residency (`0 MB` idle AI RAM).
// - Manages the shared byte-bounded `R8` `AlphaMatteCache` (`.cpmt` compressed disk files + LRU RAM).
// - Exposes permissive Apache-2.0/MIT matting presets, GPL/non-commercial exclusion warnings,
//   feather/edgeExpand/invert controls, and trim/model stale-matte detection routed via Undo/Redo.
class BackgroundRemovalController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool canRemoveBackground READ canRemoveBackground NOTIFY clipMatteStateChanged)
    Q_PROPERTY(QVariantList modelPresets READ modelPresets NOTIFY modelStatusChanged)
    Q_PROPERTY(QString selectedModelId READ selectedModelId WRITE setSelectedModelId NOTIFY modelStatusChanged)
    Q_PROPERTY(QString customModelFilePath READ customModelFilePath WRITE setCustomModelFilePath NOTIFY modelStatusChanged)
    Q_PROPERTY(bool selectedModelAvailable READ selectedModelAvailable NOTIFY modelStatusChanged)
    Q_PROPERTY(QString modelStatusHint READ modelStatusHint NOTIFY modelStatusChanged)
    Q_PROPERTY(QString licenseComplianceNotice READ licenseComplianceNotice CONSTANT)

    Q_PROPERTY(int providerMode READ providerMode WRITE setProviderMode NOTIFY providerChanged)
    Q_PROPERTY(QString activeProviderText READ activeProviderText NOTIFY providerChanged)

    Q_PROPERTY(bool isGenerating READ isGenerating NOTIFY generationStateChanged)
    Q_PROPERTY(bool isPausedForPlayback READ isPausedForPlayback NOTIFY generationStateChanged)
    Q_PROPERTY(double progress READ progress NOTIFY generationStateChanged)
    Q_PROPERTY(QString phaseText READ phaseText NOTIFY generationStateChanged)
    Q_PROPERTY(bool modelCurrentlyLoaded READ modelCurrentlyLoaded NOTIFY residencyChanged)
    Q_PROPERTY(double loadedModelMegabytes READ loadedModelMegabytes NOTIFY residencyChanged)

    Q_PROPERTY(bool clipBgEnabled READ clipBgEnabled WRITE setClipBgEnabled NOTIFY clipMatteStateChanged)
    Q_PROPERTY(bool clipHasMatteCache READ clipHasMatteCache NOTIFY clipMatteStateChanged)
    Q_PROPERTY(bool clipHasValidMatte READ clipHasValidMatte NOTIFY clipMatteStateChanged)
    Q_PROPERTY(bool clipMatteStale READ clipMatteStale NOTIFY clipMatteStateChanged)
    Q_PROPERTY(double clipFeather READ clipFeather WRITE setClipFeather NOTIFY clipMatteStateChanged)
    Q_PROPERTY(double clipEdgeExpand READ clipEdgeExpand WRITE setClipEdgeExpand NOTIFY clipMatteStateChanged)
    Q_PROPERTY(bool clipInvert READ clipInvert WRITE setClipInvert NOTIFY clipMatteStateChanged)

public:
    BackgroundRemovalController(ProjectController& projectController,
                                PlaybackController& playbackController,
                                TimelineController& timelineController,
                                QObject* parent = nullptr);
    ~BackgroundRemovalController() override;

    [[nodiscard]] ai::EphemeralModelManager& modelManager() noexcept { return modelManager_; }
    [[nodiscard]] std::shared_ptr<ai::AlphaMatteCache> matteCache() const noexcept {
        return matteCache_;
    }
    void setMattingBackendForTesting(std::shared_ptr<ai::IMattingBackend> backend);
    void shutdown();

    [[nodiscard]] bool canRemoveBackground() const;
    [[nodiscard]] QVariantList modelPresets() const;
    [[nodiscard]] QString selectedModelId() const { return selectedModelId_; }
    void setSelectedModelId(const QString& id);

    [[nodiscard]] QString customModelFilePath() const { return customModelFilePath_; }
    void setCustomModelFilePath(const QString& path);
    Q_INVOKABLE void setCustomModelFileUrl(const QUrl& fileUrl);

    [[nodiscard]] bool selectedModelAvailable() const;
    // The selected matting model, or empty when it is not installed or not allowed
    [[nodiscard]] std::filesystem::path availableModelPath() const;
    [[nodiscard]] QString modelStatusHint() const;
    [[nodiscard]] QString licenseComplianceNotice() const;

    // 0 = Auto (DirectML GPU -> CPU Fallback), 1 = CPU Only
    [[nodiscard]] int providerMode() const noexcept { return providerMode_; }
    void setProviderMode(int mode);
    [[nodiscard]] QString activeProviderText() const { return activeProviderText_; }

    [[nodiscard]] bool isGenerating() const noexcept { return isGenerating_; }
    [[nodiscard]] bool isPausedForPlayback() const noexcept { return isPausedForPlayback_; }
    [[nodiscard]] double progress() const noexcept { return progress_; }
    [[nodiscard]] QString phaseText() const { return phaseText_; }
    [[nodiscard]] bool modelCurrentlyLoaded() const noexcept { return modelCurrentlyLoaded_; }
    [[nodiscard]] double loadedModelMegabytes() const noexcept { return loadedModelMb_; }

    [[nodiscard]] bool clipBgEnabled() const;
    void setClipBgEnabled(bool enabled);

    [[nodiscard]] bool clipHasMatteCache() const;
    [[nodiscard]] bool clipHasValidMatte() const;
    [[nodiscard]] bool clipMatteStale() const;

    [[nodiscard]] double clipFeather() const;
    void setClipFeather(double feather01);

    [[nodiscard]] double clipEdgeExpand() const;
    void setClipEdgeExpand(double expandNeg1ToPos1);

    [[nodiscard]] bool clipInvert() const;
    void setClipInvert(bool invert);

    Q_INVOKABLE void refreshModelStatus();
    Q_INVOKABLE bool generateMatteForSelectedClip();
    Q_INVOKABLE void cancelMatteGeneration();
    Q_INVOKABLE bool clearMatteForSelectedClip();

Q_SIGNALS:
    void modelStatusChanged();
    void providerChanged();
    void generationStateChanged();
    void residencyChanged();
    void clipMatteStateChanged();

private:
    struct SelectedVideoClipRef {
        core::SequenceId sequenceId;
        const core::Track* track = nullptr;
        const core::Clip* clip = nullptr;
        const core::MediaAsset* asset = nullptr;
    };

    [[nodiscard]] SelectedVideoClipRef findSelectedVideoClip() const;
    bool commitBgMutation(const std::string& mergeKey,
                          const std::string& description,
                          const std::function<void(core::BackgroundRemovalSettings&)>& mutator);
    void syncSelectionModelHint();
    void syncResidencySnapshot();

    ProjectController& projectController_;
    PlaybackController& playbackController_;
    TimelineController& timelineController_;

    std::filesystem::path mattingModelsDir_;
    ai::EphemeralModelManager modelManager_;
    std::shared_ptr<ai::AlphaMatteCache> matteCache_;
    ai::VideoBackgroundRemover remover_;
    bool hasCustomBackendOverride_ = false;

    QString selectedModelId_ = QStringLiteral("modnet-apache2");
    QString customModelFilePath_;
    int providerMode_ = 0;
    QString activeProviderText_ = QStringLiteral("Auto (DirectML → CPU)");

    bool isGenerating_ = false;
    bool isPausedForPlayback_ = false;
    double progress_ = 0.0;
    QString phaseText_ = QStringLiteral("Idle");
    bool modelCurrentlyLoaded_ = false;
    double loadedModelMb_ = 0.0;
};

} // namespace cutpro::app
