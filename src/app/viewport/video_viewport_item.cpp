#include "viewport/video_viewport_item.h"

#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <QColor>

#include <algorithm>
#include <cmath>
#include <vector>

namespace cutpro::app {

namespace {

// One picture of many layers may need more for a moment than is worth keeping
constexpr std::size_t kMostForAPicture = 384ULL * 1024ULL * 1024ULL;

class VideoViewportItemRenderer final : public QQuickRhiItemRenderer {
public:
    VideoViewportItemRenderer() = default;
    ~VideoViewportItemRenderer() override {
        transientPlanes_.clear();
        compositor_.reset();
        texturePool_.reset();
        rhiContext_.reset();
    }

    void initialize(QRhiCommandBuffer* /*cb*/) override {
        QRhi* activeRhi = rhi();
        if (!activeRhi) {
            return;
        }

        if (!rhiContext_ || rhiContext_->rhi() != activeRhi) {
            transientPlanes_.clear();
            compositor_.reset();
            texturePool_.reset();
            rhiContext_.reset();

            auto ctxRes = render::RhiContext::fromExternalRhi(activeRhi);
            if (!ctxRes) {
                return;
            }
            rhiContext_ = std::move(ctxRes).value();
            texturePool_ = std::make_unique<render::TexturePool>(activeRhi, std::max(gpuBudgetBytes_, kMostForAPicture));
            texturePool_->setKeepBytes(gpuBudgetBytes_);
            compositor_ = std::make_unique<render::Compositor>(*rhiContext_, *texturePool_);
        }
    }

    void synchronize(QQuickRhiItem* item) override {
        auto* viewportItem = static_cast<VideoViewportItem*>(item);
        frameDesc_ = viewportItem->currentFrameDescriptor();
        dualFrameDesc_ = viewportItem->currentDualFrameDescriptor();
        gpuBudgetBytes_ = viewportItem->gpuTextureBudgetBytes();
        if (texturePool_) {
            texturePool_->setKeepBytes(gpuBudgetBytes_);
        }
        if (QRhi* activeRhi = rhi()) {
            viewportItem->setMirrorVertically(activeRhi->isYUpInFramebuffer());
        }
    }

    void render(QRhiCommandBuffer* cb) override {
        // Return previous frame's NV12/P010LE plane textures to `TexturePool` for zero-alloc reuse
        transientPlanes_.clear();

        QRhiRenderTarget* rt = renderTarget();
        if (!cb || !rt) {
            return;
        }

        if (compositor_ && dualFrameDesc_) {
            const auto res = compositor_->recordDualCompositePass(
                cb, rt, rt->renderPassDescriptor(), *dualFrameDesc_, transientPlanes_);
            if (res) {
                return;
            }
        }

        if (compositor_ && frameDesc_) {
            const auto res = compositor_->recordCompositePass(
                cb, rt, rt->renderPassDescriptor(), *frameDesc_, transientPlanes_);
            if (res) {
                return;
            }
        }

        // Clean studio-black fallback pass before first decoded frame arrives
        cb->beginPass(rt, QColor(8, 9, 12, 255), {1.0f, 0});
        cb->endPass();
    }

private:
    std::unique_ptr<render::RhiContext> rhiContext_;
    std::unique_ptr<render::TexturePool> texturePool_;
    std::unique_ptr<render::Compositor> compositor_;
    std::shared_ptr<const render::RenderFrameDescriptor> frameDesc_;
    std::shared_ptr<const render::DualRenderFrameDescriptor> dualFrameDesc_;
    std::vector<render::PooledTexture> transientPlanes_;
    std::size_t gpuBudgetBytes_ = 192ULL * 1024ULL * 1024ULL;
};

} // namespace

VideoViewportItem::VideoViewportItem(QQuickItem* parent)
    : QQuickRhiItem(parent) {
    setAlphaBlending(false);
    setFixedColorBufferWidth(960);
    setFixedColorBufferHeight(540);
}

QQuickRhiItemRenderer* VideoViewportItem::createRenderer() {
    return new VideoViewportItemRenderer();
}

void VideoViewportItem::setPlayback(PlaybackController* controller) {
    if (playback_ == controller) {
        return;
    }

    if (playback_) {
        disconnect(playback_, nullptr, this, nullptr);
    }

    playback_ = controller;

    if (playback_) {
        gpuTextureBudgetBytes_ = playback_->gpuTextureBudgetBytes();
        connect(playback_,
                &PlaybackController::frameReady,
                this,
                &VideoViewportItem::pullLatestFrame);
        connect(playback_,
                &PlaybackController::sequenceAspectChanged,
                this,
                &VideoViewportItem::syncSequenceAspect);
        connect(playback_, &PlaybackController::memoryLimitsChanged, this, [this] {
            gpuTextureBudgetBytes_ = playback_->gpuTextureBudgetBytes();
            update();
        });
        syncSequenceAspect();
        pullLatestFrame();
    }

    Q_EMIT playbackChanged();
}

void VideoViewportItem::pullLatestFrame() {
    if (!playback_) {
        return;
    }

    auto nextDual = playback_->latestDualFrameDescriptor();
    if (nextDual) {
        currentDualFrame_ = std::move(nextDual);
        const int targetW =
            static_cast<int>(std::max<std::uint32_t>(4U, currentDualFrame_->targetWidth));
        const int targetH =
            static_cast<int>(std::max<std::uint32_t>(2U, currentDualFrame_->targetHeight));
        if (fixedColorBufferWidth() != targetW) {
            setFixedColorBufferWidth(targetW);
        }
        if (fixedColorBufferHeight() != targetH) {
            setFixedColorBufferHeight(targetH);
        }
        update();
        return;
    }

    currentDualFrame_.reset();
    auto nextFrame = playback_->latestFrameDescriptor();
    if (!nextFrame) {
        return;
    }

    currentFrame_ = std::move(nextFrame);
    const int targetW = static_cast<int>(std::max<std::uint32_t>(2U, currentFrame_->targetWidth));
    const int targetH = static_cast<int>(std::max<std::uint32_t>(2U, currentFrame_->targetHeight));
    if (fixedColorBufferWidth() != targetW) {
        setFixedColorBufferWidth(targetW);
    }
    if (fixedColorBufferHeight() != targetH) {
        setFixedColorBufferHeight(targetH);
    }
    update();
}

void VideoViewportItem::syncSequenceAspect() {
    if (!playback_) {
        return;
    }
    const double nextAspect = playback_->sequenceAspectRatio();
    if (nextAspect > 0.05 && std::abs(sequenceAspectRatio_ - nextAspect) > 1e-5) {
        sequenceAspectRatio_ = nextAspect;
        Q_EMIT sequenceAspectRatioChanged();
    }
}

} // namespace cutpro::app
