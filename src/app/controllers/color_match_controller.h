#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"

#include <cutpro/core/math/color_match.h>
#include <cutpro/core/math/cube_lut.h>
#include <cutpro/media/analysis/color_match_analyzer.h>

#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantList>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

class QQuickImageProvider;

namespace cutpro::app {

// Matches the colour of one or more selected timeline clips to another timeline clip at a chosen
// time or to a still picture.
// - Decodes only small downscaled frames on a cancellable background worker that throttles during
//   playback, never keeping full-resolution frames in RAM.
// - Shows Reference and Current Clip side by side (both in the Color tab and in the main GPU
//   viewport) before applying, and writes normal editable `ColorGrade` controls as one undo step.
class ColorMatchController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool canMatch READ canMatch NOTIFY stateChanged)
    Q_PROPERTY(bool comparing READ comparing WRITE setComparing NOTIFY stateChanged)
    Q_PROPERTY(int referenceMode READ referenceMode WRITE setReferenceMode NOTIFY stateChanged)
    Q_PROPERTY(QVariantList referenceClips READ referenceClips NOTIFY stateChanged)
    Q_PROPERTY(QVariantList projectPictures READ projectPictures NOTIFY stateChanged)
    Q_PROPERTY(QString referenceClipId READ referenceClipId NOTIFY stateChanged)
    Q_PROPERTY(double referenceTimeSeconds READ referenceTimeSeconds WRITE setReferenceTimeSeconds NOTIFY stateChanged)
    Q_PROPERTY(double referenceDurationSeconds READ referenceDurationSeconds NOTIFY stateChanged)
    Q_PROPERTY(QString referenceTimeText READ referenceTimeText NOTIFY stateChanged)
    Q_PROPERTY(bool canUsePlayheadTime READ canUsePlayheadTime NOTIFY stateChanged)
    Q_PROPERTY(QString referencePictureAssetId READ referencePictureAssetId NOTIFY stateChanged)
    Q_PROPERTY(QString referenceName READ referenceName NOTIFY stateChanged)
    Q_PROPERTY(bool hasReference READ hasReference NOTIFY stateChanged)
    Q_PROPERTY(bool readyToApply READ readyToApply NOTIFY stateChanged)
    Q_PROPERTY(bool showOriginalInPreview READ showOriginalInPreview WRITE setShowOriginalInPreview NOTIFY previewChanged)

    Q_PROPERTY(double strength READ strength WRITE setStrength NOTIFY optionsChanged)
    Q_PROPERTY(bool protectSkinTones READ protectSkinTones WRITE setProtectSkinTones NOTIFY optionsChanged)
    Q_PROPERTY(bool keepExistingExtras READ keepExistingExtras WRITE setKeepExistingExtras NOTIFY optionsChanged)

    Q_PROPERTY(int targetClipCount READ targetClipCount NOTIFY stateChanged)
    Q_PROPERTY(int gradedTargetClipCount READ gradedTargetClipCount NOTIFY stateChanged)
    Q_PROPERTY(bool targetsHaveExtras READ targetsHaveExtras NOTIFY stateChanged)
    Q_PROPERTY(QString gradeOverwriteNotice READ gradeOverwriteNotice NOTIFY stateChanged)
    Q_PROPERTY(QString targetSummaryText READ targetSummaryText NOTIFY stateChanged)

    Q_PROPERTY(QString referencePreviewUrl READ referencePreviewUrl NOTIFY previewChanged)
    Q_PROPERTY(QString currentPreviewUrl READ currentPreviewUrl NOTIFY previewChanged)

    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(double progress READ progress NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    enum ReferenceMode : int {
        TimelineClip = 0,
        StillPicture = 1,
    };
    Q_ENUM(ReferenceMode)

    static constexpr const char* kImageProviderId = "colormatch";

    struct SharedPreviewImages {
        std::mutex mutex;
        core::ColorMatchFrame refFrame;
        core::ColorMatchFrame targetUngradedFrame;
        core::ColorGrade targetExistingGrade;
        std::shared_ptr<const core::CubeLut> targetExistingLut;
        core::ColorGrade targetCandidateGrade;
        std::shared_ptr<const core::CubeLut> targetCandidateLut;
        core::RationalTime targetLocalTime{0, core::Rational{1, 1}};
    };

    ColorMatchController(ProjectController& projectController,
                         PlaybackController& playbackController,
                         TimelineController& timelineController,
                         QObject* parent = nullptr);
    ~ColorMatchController() override;

    [[nodiscard]] bool canMatch() const;
    [[nodiscard]] bool comparing() const noexcept { return comparing_; }
    void setComparing(bool on);

    [[nodiscard]] int referenceMode() const noexcept { return referenceMode_; }
    void setReferenceMode(int mode);

    [[nodiscard]] QVariantList referenceClips() const;
    [[nodiscard]] QVariantList projectPictures() const;

    [[nodiscard]] QString referenceClipId() const { return referenceClipId_; }
    [[nodiscard]] double referenceTimeSeconds() const noexcept { return referenceTimeSeconds_; }
    void setReferenceTimeSeconds(double localSeconds);
    [[nodiscard]] double referenceDurationSeconds() const;
    [[nodiscard]] QString referenceTimeText() const;
    [[nodiscard]] bool canUsePlayheadTime() const;

    [[nodiscard]] QString referencePictureAssetId() const { return referencePictureAssetId_; }
    [[nodiscard]] QString referenceName() const;
    [[nodiscard]] bool hasReference() const;
    [[nodiscard]] bool readyToApply() const noexcept;
    [[nodiscard]] bool showOriginalInPreview() const noexcept { return showOriginalInPreview_; }
    void setShowOriginalInPreview(bool showOriginal);

    [[nodiscard]] double strength() const noexcept { return static_cast<double>(strength_); }
    void setStrength(double strength01);

    [[nodiscard]] bool protectSkinTones() const noexcept { return protectSkinTones_; }
    void setProtectSkinTones(bool enabled);

    [[nodiscard]] bool keepExistingExtras() const noexcept { return keepExistingExtras_; }
    void setKeepExistingExtras(bool keep);

    [[nodiscard]] int targetClipCount() const;
    [[nodiscard]] int gradedTargetClipCount() const;
    [[nodiscard]] bool targetsHaveExtras() const;
    [[nodiscard]] QString gradeOverwriteNotice() const;
    [[nodiscard]] QString targetSummaryText() const;

    [[nodiscard]] QString referencePreviewUrl() const;
    [[nodiscard]] QString currentPreviewUrl() const;

    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] double progress() const noexcept { return progress_; }
    [[nodiscard]] QString statusText() const { return statusText_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

    // Candidate grades solved for the current selection (keyed by ClipId string), for inspection/tests.
    [[nodiscard]] std::optional<core::ColorGrade> candidateGradeForClip(const QString& clipId) const;

    [[nodiscard]] QQuickImageProvider* createImageProvider() const;

    Q_INVOKABLE void startMatching();
    Q_INVOKABLE void closeMatching();
    Q_INVOKABLE bool selectReferenceClip(const QString& clipId, double atLocalSeconds = -1.0);
    Q_INVOKABLE bool usePlayheadForReferenceTime();
    Q_INVOKABLE bool selectProjectPicture(const QString& assetId);
    Q_INVOKABLE bool chooseReferencePictureUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool chooseReferencePicturePath(const QString& localPath);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE bool apply();

    void shutdown();

Q_SIGNALS:
    void stateChanged();
    void optionsChanged();
    void previewChanged();
    void statusChanged();

private:
    struct VisualClipEntry {
        const core::Track* track = nullptr;
        const core::Clip* clip = nullptr;
        const core::MediaAsset* asset = nullptr;
    };

    struct TargetSpec {
        core::Clip clip;
        std::filesystem::path filePath;
        core::MediaKind mediaKind = core::MediaKind::Video;
        core::EvaluatedInputColor inputColor{};
        core::RationalTime previewLocalTime{0, core::Rational{1, 1}};
        std::string cacheKey;
    };

    struct ReferenceSpec {
        bool isPicture = false;
        std::filesystem::path filePath;
        core::MediaKind mediaKind = core::MediaKind::Image;
        core::Clip clip;
        core::EvaluatedInputColor inputColor{};
        core::RationalTime focusLocalTime{0, core::Rational{1, 1}};
        bool probeExternalPicture = false;
        std::string cacheKey;
    };

    struct AnalyzedTarget {
        core::ClipId clipId;
        std::string cacheKey;
        media::AnalyzedColorMatchSource analysis;
        std::shared_ptr<const core::CubeLut> existingLut;
        core::RationalTime previewLocalTime{0, core::Rational{1, 1}};
    };

    struct WorkerJob {
        std::uint64_t generation = 0;
        core::SequenceId sequenceId;
        ReferenceSpec refSpec;
        std::optional<media::AnalyzedColorMatchSource> cachedRef;
        std::optional<core::MediaAsset> cachedExternalAsset;
        std::vector<TargetSpec> targetSpecs;
        std::unordered_map<std::string, AnalyzedTarget> knownTargets;
        std::stop_token stopToken;
    };

    struct WorkerOutput {
        std::uint64_t generation = 0;
        core::SequenceId sequenceId;
        std::string refCacheKey;
        media::AnalyzedColorMatchSource refAnalysis;
        std::optional<core::MediaAsset> externalPictureAsset;
        std::vector<AnalyzedTarget> targets;
        QString errorMessage;
        bool cancelled = false;
    };

    [[nodiscard]] std::vector<VisualClipEntry> selectedTargetEntries() const;
    [[nodiscard]] std::optional<VisualClipEntry> findVisualMediaClip(const QString& clipId) const;
    void pickDefaultReferenceIfEmpty();
    void startAnalysisIfReady();
    void recomputeSolvedGradesAndSyncPreview();
    void syncViewportMonitor();
    void clearAnalyzedState();
    void setStatus(const QString& text, bool isError);
    void workerLoop(std::stop_token threadStop);
    void finishWorkerJob(WorkerOutput output);

    ProjectController& projectController_;
    PlaybackController& playbackController_;
    TimelineController& timelineController_;

    bool comparing_ = false;
    int referenceMode_ = TimelineClip;
    QString referenceClipId_;
    double referenceTimeSeconds_ = 0.0;
    QString referencePictureAssetId_;
    std::filesystem::path referencePictureFile_;

    float strength_ = 1.0f;
    bool protectSkinTones_ = false;
    bool keepExistingExtras_ = true;
    bool showOriginalInPreview_ = false;

    bool busy_ = false;
    double progress_ = 0.0;
    QString statusText_;
    bool statusIsError_ = false;

    std::uint64_t generation_ = 0;
    std::uint64_t previewRevision_ = 1;
    std::uint64_t monitorVersion_ = 1;

    // Bounded session cache (cleared on closeMatching / projectReset; <= 24 clip entries max)
    static constexpr std::size_t kMaxCachedTargets = 24U;
    std::string cachedRefKey_;
    std::optional<media::AnalyzedColorMatchSource> cachedRefAnalysis_;
    std::optional<core::MediaAsset> cachedExternalPictureAsset_;
    std::deque<AnalyzedTarget> cachedTargetLru_;

    // Active solved state for the current selection
    core::SequenceId analyzedSequenceId_;
    std::optional<media::AnalyzedColorMatchSource> activeRef_;
    std::optional<core::MediaAsset> activeExternalPictureAsset_;
    std::vector<AnalyzedTarget> activeTargets_;
    std::unordered_map<std::string, core::ColorGrade> solvedGrades_;

    std::shared_ptr<SharedPreviewImages> sharedPreviews_ =
        std::make_shared<SharedPreviewImages>();

    std::mutex workerMutex_;
    std::condition_variable_any workerCv_;
    std::optional<WorkerJob> pendingJob_;
    std::stop_source activeJobStop_;
    std::jthread workerThread_;
    bool shutDown_ = false;
};

} // namespace cutpro::app
