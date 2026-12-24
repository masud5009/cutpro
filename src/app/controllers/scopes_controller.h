#pragma once

#include "controllers/playback_controller.h"

#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>
#include <cutpro/render/scopes/scope_analyzer.h>

#include <QObject>
#include <QVariantList>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>

namespace cutpro::app {

// Off-UI-thread real-time GPU Video Scopes controller (`320x180` downsampled target).
// - Strictly 0% CPU and 0 GPU passes when `panelVisible == false` (lazy RHI initialization).
// - Evaluates Waveform (Luma), RGB Parade, Vectorscope (with Rec.709 SMPTE 75% targets &
//   123-deg skin-tone I-line), and 256-bin R/G/B/Luma Histograms off-thread when visible.
class ScopesController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool panelVisible READ panelVisible WRITE setPanelVisible NOTIFY panelVisibleChanged)
    Q_PROPERTY(int scopeMode READ scopeMode WRITE setScopeMode NOTIFY scopeModeChanged)
    Q_PROPERTY(quint64 revision READ revision NOTIFY scopesUpdated)
    Q_PROPERTY(QVariantList waveformTrace READ waveformTrace NOTIFY scopesUpdated)
    Q_PROPERTY(QVariantList paradeTraceR READ paradeTraceR NOTIFY scopesUpdated)
    Q_PROPERTY(QVariantList paradeTraceG READ paradeTraceG NOTIFY scopesUpdated)
    Q_PROPERTY(QVariantList paradeTraceB READ paradeTraceB NOTIFY scopesUpdated)
    Q_PROPERTY(QVariantList vectorscopeTrace READ vectorscopeTrace NOTIFY scopesUpdated)
    Q_PROPERTY(QVariantList histR READ histR NOTIFY scopesUpdated)
    Q_PROPERTY(QVariantList histG READ histG NOTIFY scopesUpdated)
    Q_PROPERTY(QVariantList histB READ histB NOTIFY scopesUpdated)
    Q_PROPERTY(QVariantList histLuma READ histLuma NOTIFY scopesUpdated)
    Q_PROPERTY(QVariantList smpteTargets READ smpteTargets CONSTANT)
    Q_PROPERTY(double skinToneEndX READ skinToneEndX CONSTANT)
    Q_PROPERTY(double skinToneEndY READ skinToneEndY CONSTANT)

public:
    enum ScopeMode : int {
        All2x2 = 0,
        Waveform = 1,
        RgbParade = 2,
        Vectorscope = 3,
        Histogram = 4,
    };
    Q_ENUM(ScopeMode)

    explicit ScopesController(PlaybackController& playbackController, QObject* parent = nullptr);
    ~ScopesController() override;

    [[nodiscard]] bool panelVisible() const noexcept {
        return panelVisible_.load(std::memory_order_acquire);
    }
    void setPanelVisible(bool visible);
    Q_INVOKABLE void togglePanel() { setPanelVisible(!panelVisible()); }

    [[nodiscard]] int scopeMode() const noexcept { return scopeMode_; }
    void setScopeMode(int mode);

    [[nodiscard]] quint64 revision() const noexcept {
        return revision_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t evaluatedFramesCount() const noexcept {
        return evaluatedFramesCount_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::shared_ptr<const render::ScopeFrameData> latestScopeData() const;

    [[nodiscard]] QVariantList waveformTrace() const;
    [[nodiscard]] QVariantList paradeTraceR() const;
    [[nodiscard]] QVariantList paradeTraceG() const;
    [[nodiscard]] QVariantList paradeTraceB() const;
    [[nodiscard]] QVariantList vectorscopeTrace() const;
    [[nodiscard]] QVariantList histR() const;
    [[nodiscard]] QVariantList histG() const;
    [[nodiscard]] QVariantList histB() const;
    [[nodiscard]] QVariantList histLuma() const;
    [[nodiscard]] QVariantList smpteTargets() const;
    [[nodiscard]] double skinToneEndX() const noexcept;
    [[nodiscard]] double skinToneEndY() const noexcept;

    Q_INVOKABLE void requestRefresh();
    void shutdown();

Q_SIGNALS:
    void panelVisibleChanged();
    void scopeModeChanged();
    void scopesUpdated();

private:
    void enqueueFrameIfVisible(std::shared_ptr<const render::RenderFrameDescriptor> desc);
    void workerLoop(std::stop_token stopToken);

    PlaybackController& playbackController_;
    std::atomic<bool> panelVisible_{false};
    int scopeMode_ = All2x2;
    std::atomic<quint64> revision_{0};
    std::atomic<std::uint64_t> evaluatedFramesCount_{0};
    bool shutDown_ = false;

    std::mutex queueMutex_;
    std::condition_variable_any queueCv_;
    std::shared_ptr<const render::RenderFrameDescriptor> pendingDescriptor_;

    mutable std::mutex dataMutex_;
    std::shared_ptr<const render::ScopeFrameData> latestScopeData_;
    QVariantList waveformTrace_;
    QVariantList paradeTraceR_;
    QVariantList paradeTraceG_;
    QVariantList paradeTraceB_;
    QVariantList vectorscopeTrace_;
    QVariantList histR_;
    QVariantList histG_;
    QVariantList histB_;
    QVariantList histLuma_;

    std::jthread workerThread_;
};

} // namespace cutpro::app
