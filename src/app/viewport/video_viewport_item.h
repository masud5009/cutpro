#pragma once

#include "controllers/playback_controller.h"

#include <cutpro/render/graph/render_types.h>

#include <QtQuick/QQuickRhiItem>

#include <cstddef>
#include <memory>

namespace cutpro::app {

// Shared-device GPU video viewport (`QQuickRhiItem` in Qt 6.8.3).
// Wraps Qt Quick's OWN `QRhi*` via `RhiContext::fromExternalRhi(rhi())` — ZERO second D3D11 device —
// and records `Compositor::recordCompositePass()` directly into the item's `QRhiRenderTarget`
// at `PreviewScale` (`Full` / `1/2` / `1/4`) resolution.
class VideoViewportItem : public QQuickRhiItem {
    Q_OBJECT

    Q_PROPERTY(cutpro::app::PlaybackController* playback READ playback WRITE setPlayback NOTIFY playbackChanged)
    Q_PROPERTY(double sequenceAspectRatio READ sequenceAspectRatio NOTIFY sequenceAspectRatioChanged)

public:
    explicit VideoViewportItem(QQuickItem* parent = nullptr);
    ~VideoViewportItem() override = default;

    [[nodiscard]] QQuickRhiItemRenderer* createRenderer() override;

    [[nodiscard]] PlaybackController* playback() const noexcept { return playback_; }
    void setPlayback(PlaybackController* controller);

    [[nodiscard]] double sequenceAspectRatio() const noexcept { return sequenceAspectRatio_; }

    [[nodiscard]] std::shared_ptr<const render::RenderFrameDescriptor>
    currentFrameDescriptor() const noexcept {
        return currentFrame_;
    }

    [[nodiscard]] std::shared_ptr<const render::DualRenderFrameDescriptor>
    currentDualFrameDescriptor() const noexcept {
        return currentDualFrame_;
    }

    [[nodiscard]] std::size_t gpuTextureBudgetBytes() const noexcept {
        return gpuTextureBudgetBytes_;
    }

Q_SIGNALS:
    void playbackChanged();
    void sequenceAspectRatioChanged();

private Q_SLOTS:
    void pullLatestFrame();
    void syncSequenceAspect();

private:
    PlaybackController* playback_ = nullptr;
    std::shared_ptr<const render::RenderFrameDescriptor> currentFrame_;
    std::shared_ptr<const render::DualRenderFrameDescriptor> currentDualFrame_;
    std::size_t gpuTextureBudgetBytes_ = 192ULL * 1024ULL * 1024ULL;
    double sequenceAspectRatio_ = 16.0 / 9.0;
};

} // namespace cutpro::app
