#include "controllers/background_removal_controller.h"

#include <cutpro/core/commands/matting_commands.h>

#include <QMetaObject>
#include <QPointer>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <system_error>
#include <utility>
#include <variant>

namespace cutpro::app {

namespace {

[[nodiscard]] std::filesystem::path qStringToPath(const QString& s) {
    const QByteArray u8 = s.toUtf8();
    return std::filesystem::path(std::u8string(u8.begin(), u8.end()));
}

[[nodiscard]] QString pathToQString(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

[[nodiscard]] QString stdStrToQString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

[[nodiscard]] std::size_t computeMatteRamBudgetBytes(
    const core::MemoryBudgetManager& budgetMgr) noexcept {
    const std::size_t frameCap = budgetMgr.currentBudgets().frameCacheMaxBytes;
    constexpr std::size_t kMinCap = 16ULL * 1024ULL * 1024ULL;
    constexpr std::size_t kMaxCap = 64ULL * 1024ULL * 1024ULL;
    return std::clamp(frameCap / 8U, kMinCap, kMaxCap);
}

} // namespace

BackgroundRemovalController::BackgroundRemovalController(ProjectController& projectController,
                                                         PlaybackController& playbackController,
                                                         TimelineController& timelineController,
                                                         QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      playbackController_(playbackController),
      timelineController_(timelineController),
      mattingModelsDir_(
          ai::OnnxSessionFactory::defaultMattingModelsDirectory(projectController.appDataRoot())),
      modelManager_(mattingModelsDir_),
      matteCache_(std::make_shared<ai::AlphaMatteCache>(
          projectController.appDataRoot() / "mattes",
          computeMatteRamBudgetBytes(projectController.memoryBudgetManager()),
          512ULL * 1024ULL * 1024ULL)),
      remover_(modelManager_, matteCache_) {
    std::error_code ec;
    std::filesystem::create_directories(mattingModelsDir_, ec);

    connect(&playbackController_,
            &PlaybackController::playbackStateChanged,
            this,
            [this](bool playing) {
                remover_.setPlaybackActive(playing);
                if (isGenerating_ && isPausedForPlayback_ != playing) {
                    isPausedForPlayback_ = playing;
                    Q_EMIT generationStateChanged();
                }
            });

    connect(&timelineController_, &TimelineController::selectionChanged, this, [this]() {
        syncSelectionModelHint();
        Q_EMIT clipMatteStateChanged();
    });

    connect(&projectController_, &ProjectController::projectMutated, this, [this]() {
        Q_EMIT clipMatteStateChanged();
    });

    connect(&projectController_, &ProjectController::projectReset, this, [this]() {
        syncSelectionModelHint();
        Q_EMIT clipMatteStateChanged();
    });

    syncResidencySnapshot();
}

BackgroundRemovalController::~BackgroundRemovalController() {
    shutdown();
}

void BackgroundRemovalController::shutdown() {
    remover_.cancelAsync();
    remover_.waitForIdle();
    syncResidencySnapshot();
}

void BackgroundRemovalController::setMattingBackendForTesting(
    std::shared_ptr<ai::IMattingBackend> backend) {
    hasCustomBackendOverride_ = (backend != nullptr);
    remover_.setBackend(std::move(backend));
    Q_EMIT modelStatusChanged();
}

BackgroundRemovalController::SelectedVideoClipRef
BackgroundRemovalController::findSelectedVideoClip() const {
    SelectedVideoClipRef ref;
    const QString selId = timelineController_.selectedClipId();
    if (selId.isEmpty()) {
        return ref;
    }

    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return ref;
    }

    const core::ClipId targetClipId{selId.toStdString()};
    for (const core::Track& track : seq->tracks) {
        if (track.type == core::TrackType::Audio) {
            continue;
        }
        for (const core::Clip& clip : track.clips) {
            if (clip.id != targetClipId) {
                continue;
            }
            const auto* mediaSrc = std::get_if<core::MediaClipSource>(&clip.source);
            if (mediaSrc == nullptr) {
                return {};
            }
            const auto aIt = projectController_.project().assets.find(mediaSrc->assetId);
            if (aIt == projectController_.project().assets.end() ||
                aIt->second.filePath.empty()) {
                return {};
            }
            ref.sequenceId = seq->id;
            ref.track = &track;
            ref.clip = &clip;
            ref.asset = &aIt->second;
            return ref;
        }
    }
    return ref;
}

bool BackgroundRemovalController::canRemoveBackground() const {
    return findSelectedVideoClip().clip != nullptr;
}

QVariantList BackgroundRemovalController::modelPresets() const {
    QVariantList out;
    const std::filesystem::path customOverride = qStringToPath(customModelFilePath_.trimmed());
    for (const ai::OnnxMattingModelPreset& p : ai::OnnxSessionFactory::builtInMattingPresets()) {
        QVariantMap m;
        m.insert(QStringLiteral("id"), stdStrToQString(p.id));
        m.insert(QStringLiteral("name"), stdStrToQString(p.displayName));
        m.insert(QStringLiteral("fileName"), stdStrToQString(p.fileName));
        m.insert(QStringLiteral("license"), stdStrToQString(p.spdxLicense));
        m.insert(QStringLiteral("available"),
                 hasCustomBackendOverride_ ||
                     ai::OnnxSessionFactory::isMattingModelAvailableOnDisk(
                         p.id, mattingModelsDir_, customOverride));
        out.push_back(std::move(m));
    }
    return out;
}

void BackgroundRemovalController::setSelectedModelId(const QString& id) {
    const QString trimmed = id.trimmed();
    if (trimmed.isEmpty() || selectedModelId_ == trimmed) {
        return;
    }
    selectedModelId_ = trimmed;
    Q_EMIT modelStatusChanged();
    Q_EMIT clipMatteStateChanged();
}

void BackgroundRemovalController::setCustomModelFilePath(const QString& path) {
    const QString trimmed = path.trimmed();
    if (customModelFilePath_ == trimmed) {
        return;
    }
    customModelFilePath_ = trimmed;
    Q_EMIT modelStatusChanged();
}

void BackgroundRemovalController::setCustomModelFileUrl(const QUrl& fileUrl) {
    setCustomModelFilePath(fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString());
}

bool BackgroundRemovalController::selectedModelAvailable() const {
    if (hasCustomBackendOverride_) {
        return true;
    }
    const std::filesystem::path customPath = qStringToPath(customModelFilePath_.trimmed());
    if (!customPath.empty()) {
        if (!ai::OnnxSessionFactory::validatePermissiveModelFileName(customPath)) {
            return false;
        }
    }
    return ai::OnnxSessionFactory::isMattingModelAvailableOnDisk(
        selectedModelId_.toStdString(), mattingModelsDir_, customPath);
}

QString BackgroundRemovalController::modelStatusHint() const {
    const std::filesystem::path customPath = qStringToPath(customModelFilePath_.trimmed());
    if (!customPath.empty()) {
        if (const auto validRes =
                ai::OnnxSessionFactory::validatePermissiveModelFileName(customPath);
            !validRes) {
            return QStringLiteral("Blocked: ") + stdStrToQString(validRes.error().message);
        }
    }

    const std::filesystem::path resolved = ai::OnnxSessionFactory::resolveMattingModelPath(
        selectedModelId_.toStdString(), mattingModelsDir_, customPath);
    if (selectedModelAvailable()) {
        return QStringLiteral("Ready: ") + pathToQString(resolved.filename());
    }
    return QStringLiteral("Place permissive Apache-2.0/MIT .onnx in ") +
           pathToQString(mattingModelsDir_) + QStringLiteral(" or click Browse .onnx");
}

QString BackgroundRemovalController::licenseComplianceNotice() const {
    return QStringLiteral(
        "Permitted commercial-friendly models: Apache-2.0 / MIT only "
        "(MODNet, MediaPipe Selfie Segmentation, U2-NetP). "
        "Do NOT use RobustVideoMatting / RVM (GPL-3.0) or RMBG-1.4 (non-commercial).");
}

void BackgroundRemovalController::setProviderMode(int mode) {
    const int clamped = std::clamp(mode, 0, 1);
    if (providerMode_ == clamped) {
        return;
    }
    providerMode_ = clamped;
    if (!isGenerating_) {
        activeProviderText_ = (providerMode_ == 0) ? QStringLiteral("Auto (DirectML → CPU)")
                                                   : QStringLiteral("CPU Only");
    }
    Q_EMIT providerChanged();
}

bool BackgroundRemovalController::clipBgEnabled() const {
    const auto sel = findSelectedVideoClip();
    return (sel.clip != nullptr) && sel.clip->backgroundRemoval.enabled;
}

void BackgroundRemovalController::setClipBgEnabled(bool enabled) {
    const auto sel = findSelectedVideoClip();
    if (sel.clip == nullptr || sel.clip->backgroundRemoval.enabled == enabled) {
        return;
    }
    commitBgMutation("",
                     enabled ? "Enable Background Removal" : "Disable Background Removal",
                     [enabled](core::BackgroundRemovalSettings& bg) { bg.enabled = enabled; });
}

bool BackgroundRemovalController::clipHasMatteCache() const {
    const auto sel = findSelectedVideoClip();
    return (sel.clip != nullptr) && !sel.clip->backgroundRemoval.matteCachePath.empty();
}

bool BackgroundRemovalController::clipHasValidMatte() const {
    const auto sel = findSelectedVideoClip();
    if (sel.clip == nullptr || sel.asset == nullptr) {
        return false;
    }
    return core::isMatteCacheValidForClip(
        *sel.clip, *sel.asset, selectedModelId_.toStdString());
}

bool BackgroundRemovalController::clipMatteStale() const {
    const auto sel = findSelectedVideoClip();
    if (sel.clip == nullptr || sel.asset == nullptr) {
        return false;
    }
    const auto& bg = sel.clip->backgroundRemoval;
    if (!bg.enabled && bg.matteCachePath.empty()) {
        return false;
    }
    return !core::isMatteCacheValidForClip(
        *sel.clip, *sel.asset, selectedModelId_.toStdString());
}

double BackgroundRemovalController::clipFeather() const {
    const auto sel = findSelectedVideoClip();
    return (sel.clip != nullptr) ? static_cast<double>(sel.clip->backgroundRemoval.feather)
                                 : 0.08;
}

void BackgroundRemovalController::setClipFeather(double feather01) {
    const auto sel = findSelectedVideoClip();
    if (sel.clip == nullptr) {
        return;
    }
    const auto clamped = static_cast<float>(std::clamp(feather01, 0.0, 1.0));
    if (std::abs(sel.clip->backgroundRemoval.feather - clamped) < 1e-4f) {
        return;
    }
    commitBgMutation("bg.feather:" + sel.clip->id.value(),
                     "Adjust Matte Feather",
                     [clamped](core::BackgroundRemovalSettings& bg) { bg.feather = clamped; });
}

double BackgroundRemovalController::clipEdgeExpand() const {
    const auto sel = findSelectedVideoClip();
    return (sel.clip != nullptr) ? static_cast<double>(sel.clip->backgroundRemoval.edgeExpand)
                                 : 0.0;
}

void BackgroundRemovalController::setClipEdgeExpand(double expandNeg1ToPos1) {
    const auto sel = findSelectedVideoClip();
    if (sel.clip == nullptr) {
        return;
    }
    const auto clamped = static_cast<float>(std::clamp(expandNeg1ToPos1, -1.0, 1.0));
    if (std::abs(sel.clip->backgroundRemoval.edgeExpand - clamped) < 1e-4f) {
        return;
    }
    commitBgMutation("bg.expand:" + sel.clip->id.value(),
                     "Adjust Matte Edge Expand",
                     [clamped](core::BackgroundRemovalSettings& bg) { bg.edgeExpand = clamped; });
}

bool BackgroundRemovalController::clipInvert() const {
    const auto sel = findSelectedVideoClip();
    return (sel.clip != nullptr) && sel.clip->backgroundRemoval.invert;
}

void BackgroundRemovalController::setClipInvert(bool invert) {
    const auto sel = findSelectedVideoClip();
    if (sel.clip == nullptr || sel.clip->backgroundRemoval.invert == invert) {
        return;
    }
    commitBgMutation("",
                     "Toggle Matte Invert",
                     [invert](core::BackgroundRemovalSettings& bg) { bg.invert = invert; });
}

std::filesystem::path BackgroundRemovalController::availableModelPath() const {
    if (!selectedModelAvailable()) {
        return {};
    }
    const std::filesystem::path path = ai::OnnxSessionFactory::resolveMattingModelPath(
        selectedModelId_.toStdString(), mattingModelsDir_, qStringToPath(customModelFilePath_.trimmed()));
    return ai::OnnxSessionFactory::validatePermissiveModelFileName(path) ? path : std::filesystem::path{};
}

void BackgroundRemovalController::refreshModelStatus() {
    Q_EMIT modelStatusChanged();
}

bool BackgroundRemovalController::generateMatteForSelectedClip() {
    if (isGenerating_ || remover_.isRunning()) {
        return false;
    }

    const auto sel = findSelectedVideoClip();
    if (sel.clip == nullptr || sel.asset == nullptr) {
        projectController_.setStatusMessage(
            QStringLiteral("Select a video clip on the timeline to generate an AI matte."));
        return false;
    }

    const std::string modelId = selectedModelId_.toStdString();
    const std::filesystem::path customPath = qStringToPath(customModelFilePath_.trimmed());
    const std::filesystem::path resolvedModelPath = ai::OnnxSessionFactory::resolveMattingModelPath(
        modelId, mattingModelsDir_, customPath);

    if (!hasCustomBackendOverride_) {
        if (const auto permRes =
                ai::OnnxSessionFactory::validatePermissiveModelFileName(resolvedModelPath);
            !permRes) {
            phaseText_ = stdStrToQString(permRes.error().message);
            Q_EMIT generationStateChanged();
            projectController_.setStatusMessage(phaseText_);
            return false;
        }
        if (!ai::OnnxSessionFactory::isMattingModelAvailableOnDisk(
                modelId, mattingModelsDir_, customPath)) {
            phaseText_ = QStringLiteral("ONNX model file not found");
            Q_EMIT generationStateChanged();
            projectController_.setStatusMessage(modelStatusHint());
            return false;
        }
    }

    const core::SequenceId targetSeqId = sel.sequenceId;
    const core::ClipId targetClipId = sel.clip->id;
    const core::TimeRange requiredSpan = core::computeRequiredMatteSourceSpan(*sel.clip);

    ai::MatteJobRequest req;
    req.sourceMediaPath = sel.asset->filePath;
    req.sourceRange = requiredSpan;
    req.modelId = modelId;
    req.modelPath = resolvedModelPath;
    req.providerPreference = (providerMode_ == 0) ? ai::ExecutionProviderPreference::Auto
                                                  : ai::ExecutionProviderPreference::ForceCpu;
    req.maxMatteHeight = 540;

    isGenerating_ = true;
    isPausedForPlayback_ = playbackController_.isPlaying();
    progress_ = 0.0;
    phaseText_ = QStringLiteral("Segmenting Video Background...");
    Q_EMIT generationStateChanged();

    QPointer<BackgroundRemovalController> self(this);
    const bool launched = remover_.startAsync(
        std::move(req),
        [self](const ai::MatteJobProgress& prog) {
            QMetaObject::invokeMethod(
                self.data(),
                [self, prog]() {
                    if (!self) {
                        return;
                    }
                    self->progress_ = std::clamp(prog.progress01, 0.0, 1.0);
                    self->isPausedForPlayback_ = prog.pausedForPlayback;
                    self->phaseText_ = prog.pausedForPlayback
                                           ? QStringLiteral("Paused during active playback...")
                                           : QStringLiteral("Segmenting Video (%1 frames)...")
                                                 .arg(prog.completedFrames);
                    self->syncResidencySnapshot();
                    Q_EMIT self->generationStateChanged();
                },
                Qt::QueuedConnection);
        },
        [self, targetSeqId, targetClipId, requiredSpan, modelId, customPath](
            core::Result<ai::MatteJobResult> res) {
            QMetaObject::invokeMethod(
                self.data(),
                [self,
                 targetSeqId,
                 targetClipId,
                 requiredSpan,
                 modelId,
                 customPath,
                 res = std::move(res)]() mutable {
                    if (!self) {
                        return;
                    }
                    self->isGenerating_ = false;
                    self->isPausedForPlayback_ = false;
                    self->syncResidencySnapshot();

                    if (!res) {
                        self->progress_ = 0.0;
                        self->phaseText_ = (res.error().code == core::ErrorCode::Cancelled)
                                               ? QStringLiteral("Cancelled")
                                               : stdStrToQString(res.error().message);
                        Q_EMIT self->generationStateChanged();
                        self->projectController_.setStatusMessage(self->phaseText_);
                        return;
                    }

                    const ai::MatteJobResult& out = res.value();
                    self->progress_ = 1.0;
                    self->activeProviderText_ =
                        out.fellBackToCpu
                            ? QStringLiteral("CPU (DirectML Fallback)")
                            : stdStrToQString(out.activeProvider);
                    self->phaseText_ =
                        out.reusedExistingDiskCache
                            ? QStringLiteral("Reused cached R8 matte (%1 frames)")
                                  .arg(out.frameCount)
                            : QStringLiteral("Matte ready (%1 frames via %2)")
                                  .arg(out.frameCount)
                                  .arg(self->activeProviderText_);
                    Q_EMIT self->providerChanged();
                    Q_EMIT self->generationStateChanged();

                    // Apply undoable `SetBackgroundRemovalCommand` if clip still exists
                    const core::Project& proj = self->projectController_.project();
                    const auto seqIt = proj.sequences.find(targetSeqId);
                    if (seqIt == proj.sequences.end()) {
                        return;
                    }
                    const core::Clip* existingClip = nullptr;
                    for (const core::Track& t : seqIt->second.tracks) {
                        for (const core::Clip& c : t.clips) {
                            if (c.id == targetClipId) {
                                existingClip = &c;
                                break;
                            }
                        }
                        if (existingClip != nullptr) {
                            break;
                        }
                    }
                    if (existingClip == nullptr) {
                        return;
                    }

                    core::BackgroundRemovalSettings nextBg = existingClip->backgroundRemoval;
                    nextBg.enabled = true;
                    nextBg.modelId = modelId;
                    nextBg.modelPath = customPath;
                    nextBg.matteCachePath = out.cpmtPath;
                    nextBg.matteCacheKey = out.cacheKey;
                    nextBg.matteSourceIn = requiredSpan.start();
                    nextBg.matteSourceDuration = requiredSpan.duration();
                    nextBg.sourceFileSizeSnapshot = out.sourceFileSize;
                    nextBg.sourceLastWriteTicksSnapshot = out.sourceLastWriteTicks;

                    auto cmd = std::make_unique<core::SetBackgroundRemovalCommand>(
                        targetSeqId,
                        targetClipId,
                        std::move(nextBg),
                        std::string{},
                        "Generate AI Background Matte");
                    (void)self->projectController_.executeCommand(std::move(cmd));
                    self->projectController_.setStatusMessage(self->phaseText_);
                },
                Qt::QueuedConnection);
        });

    if (!launched) {
        isGenerating_ = false;
        phaseText_ = QStringLiteral("Background remover is busy");
        Q_EMIT generationStateChanged();
        return false;
    }
    return true;
}

void BackgroundRemovalController::cancelMatteGeneration() {
    remover_.cancelAsync();
}

bool BackgroundRemovalController::clearMatteForSelectedClip() {
    const auto sel = findSelectedVideoClip();
    if (sel.clip == nullptr) {
        return false;
    }
    return commitBgMutation("", "Clear Background Matte", [](core::BackgroundRemovalSettings& bg) {
        bg.enabled = false;
        bg.matteCachePath.clear();
        bg.matteCacheKey.clear();
        bg.matteSourceDuration = core::RationalTime{0, bg.matteSourceDuration.rate()};
        bg.sourceFileSizeSnapshot = 0;
        bg.sourceLastWriteTicksSnapshot = 0;
    });
}

bool BackgroundRemovalController::commitBgMutation(
    const std::string& mergeKey,
    const std::string& description,
    const std::function<void(core::BackgroundRemovalSettings&)>& mutator) {
    const auto sel = findSelectedVideoClip();
    if (sel.clip == nullptr) {
        return false;
    }
    core::BackgroundRemovalSettings updated = sel.clip->backgroundRemoval;
    mutator(updated);
    if (updated == sel.clip->backgroundRemoval) {
        return true;
    }
    auto cmd = std::make_unique<core::SetBackgroundRemovalCommand>(
        sel.sequenceId, sel.clip->id, std::move(updated), mergeKey, description);
    return projectController_.executeCommand(std::move(cmd));
}

void BackgroundRemovalController::syncSelectionModelHint() {
    const auto sel = findSelectedVideoClip();
    if (sel.clip == nullptr) {
        return;
    }
    const auto& bg = sel.clip->backgroundRemoval;
    if (!bg.modelId.empty()) {
        const QString qId = stdStrToQString(bg.modelId);
        if (selectedModelId_ != qId) {
            selectedModelId_ = qId;
            Q_EMIT modelStatusChanged();
        }
    }
    if (!bg.modelPath.empty()) {
        const QString qCustom = pathToQString(bg.modelPath);
        if (customModelFilePath_ != qCustom) {
            customModelFilePath_ = qCustom;
            Q_EMIT modelStatusChanged();
        }
    }
}

void BackgroundRemovalController::syncResidencySnapshot() {
    const bool loaded = modelManager_.isLoaded();
    const double mb =
        static_cast<double>(modelManager_.loadedBytes()) / (1024.0 * 1024.0);
    if (modelCurrentlyLoaded_ != loaded || std::abs(loadedModelMb_ - mb) > 1e-4) {
        modelCurrentlyLoaded_ = loaded;
        loadedModelMb_ = mb;
        Q_EMIT residencyChanged();
    }
}

} // namespace cutpro::app
