#include "controllers/scopes_controller.h"

#include <QMetaObject>
#include <QPointer>
#include <QVariantMap>

#include <algorithm>
#include <utility>

namespace cutpro::app {

namespace {

// Packs non-zero cells from a `srcW x srcH` density grid into compact `int` words
// `(col << 16) | (row << 8) | intensity`, downsampling columns/rows to `dstW x dstH`
// so QML `Canvas` renders crisp phosphor traces in `< 0.5 ms`.
[[nodiscard]] QVariantList packSparseDensityGrid(const std::vector<std::uint8_t>& grid,
                                                 std::uint32_t srcW,
                                                 std::uint32_t srcH,
                                                 std::uint32_t dstW,
                                                 std::uint32_t dstH) {
    QVariantList out;
    if (grid.size() != static_cast<std::size_t>(srcW) * srcH || dstW == 0 || dstH == 0) {
        return out;
    }

    std::vector<std::uint8_t> reduced(static_cast<std::size_t>(dstW) * dstH, 0U);
    for (std::uint32_t sy = 0; sy < srcH; ++sy) {
        const std::uint32_t dy = std::min<std::uint32_t>((sy * dstH) / srcH, dstH - 1U);
        const std::size_t srcRow = static_cast<std::size_t>(sy) * srcW;
        const std::size_t dstRow = static_cast<std::size_t>(dy) * dstW;
        for (std::uint32_t sx = 0; sx < srcW; ++sx) {
            const std::uint8_t val = grid[srcRow + sx];
            if (val > 0U) {
                const std::uint32_t dx = std::min<std::uint32_t>((sx * dstW) / srcW, dstW - 1U);
                std::uint8_t& slot = reduced[dstRow + dx];
                if (val > slot) {
                    slot = val;
                }
            }
        }
    }

    out.reserve(1024);
    for (std::uint32_t y = 0; y < dstH; ++y) {
        const std::size_t rowOff = static_cast<std::size_t>(y) * dstW;
        for (std::uint32_t x = 0; x < dstW; ++x) {
            const std::uint8_t v = reduced[rowOff + x];
            if (v > 0U) {
                const int packed = (static_cast<int>(x) << 16) |
                                   (static_cast<int>(y) << 8) |
                                   static_cast<int>(v);
                out.push_back(packed);
            }
        }
    }
    return out;
}

[[nodiscard]] QVariantList packHistogram128(
    const std::array<float, render::ScopeFrameData::kHistogramBins>& src) {
    QVariantList out;
    out.reserve(128);
    for (std::size_t i = 0; i < 128U; ++i) {
        const float v = std::max(src[i * 2U], src[i * 2U + 1U]);
        out.push_back(static_cast<double>(v));
    }
    return out;
}

} // namespace

ScopesController::ScopesController(PlaybackController& playbackController, QObject* parent)
    : QObject(parent), playbackController_(playbackController) {
    connect(&playbackController_, &PlaybackController::frameReady, this, [this]() {
        if (!panelVisible_.load(std::memory_order_acquire)) {
            return; // Strictly zero scope overhead when hidden!
        }
        enqueueFrameIfVisible(playbackController_.latestFrameDescriptor());
    });

    workerThread_ = std::jthread([this](std::stop_token st) { workerLoop(std::move(st)); });
}

ScopesController::~ScopesController() {
    shutdown();
}

void ScopesController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    panelVisible_.store(false, std::memory_order_release);
    if (workerThread_.joinable()) {
        workerThread_.request_stop();
        queueCv_.notify_all();
        workerThread_.join();
    }
}

void ScopesController::setPanelVisible(bool visible) {
    const bool prev = panelVisible_.exchange(visible, std::memory_order_acq_rel);
    if (prev == visible) {
        return;
    }
    Q_EMIT panelVisibleChanged();
    if (visible) {
        requestRefresh();
    }
}

void ScopesController::setScopeMode(int mode) {
    const int clamped = std::clamp(mode, 0, 4);
    if (scopeMode_ == clamped) {
        return;
    }
    scopeMode_ = clamped;
    Q_EMIT scopeModeChanged();
}

void ScopesController::requestRefresh() {
    if (!panelVisible_.load(std::memory_order_acquire)) {
        return;
    }
    auto latest = playbackController_.latestFrameDescriptor();
    if (latest) {
        enqueueFrameIfVisible(std::move(latest));
    } else {
        playbackController_.requestFrameRefresh();
    }
}

void ScopesController::enqueueFrameIfVisible(
    std::shared_ptr<const render::RenderFrameDescriptor> desc) {
    if (!desc || !panelVisible_.load(std::memory_order_acquire)) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        pendingDescriptor_ = std::move(desc);
    }
    queueCv_.notify_one();
}

std::shared_ptr<const render::ScopeFrameData> ScopesController::latestScopeData() const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    return latestScopeData_;
}

QVariantList ScopesController::waveformTrace() const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    return waveformTrace_;
}

QVariantList ScopesController::paradeTraceR() const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    return paradeTraceR_;
}

QVariantList ScopesController::paradeTraceG() const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    return paradeTraceG_;
}

QVariantList ScopesController::paradeTraceB() const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    return paradeTraceB_;
}

QVariantList ScopesController::vectorscopeTrace() const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    return vectorscopeTrace_;
}

QVariantList ScopesController::histR() const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    return histR_;
}

QVariantList ScopesController::histG() const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    return histG_;
}

QVariantList ScopesController::histB() const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    return histB_;
}

QVariantList ScopesController::histLuma() const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    return histLuma_;
}

QVariantList ScopesController::smpteTargets() const {
    QVariantList out;
    for (const auto& t : render::ScopeAnalyzer::smpte75Targets()) {
        QVariantMap m;
        m.insert(QStringLiteral("label"), QString::fromLatin1(t.label));
        m.insert(QStringLiteral("normX"), static_cast<double>(t.normX));
        m.insert(QStringLiteral("normY"), static_cast<double>(t.normY));
        out.push_back(std::move(m));
    }
    return out;
}

double ScopesController::skinToneEndX() const noexcept {
    return static_cast<double>(render::ScopeAnalyzer::skinToneILine().endNormX);
}

double ScopesController::skinToneEndY() const noexcept {
    return static_cast<double>(render::ScopeAnalyzer::skinToneILine().endNormY);
}

void ScopesController::workerLoop(std::stop_token stopToken) {
    QPointer<ScopesController> self(this);

    // Lazily initialized only when the Scopes panel is actually opened!
    std::unique_ptr<render::RhiContext> offscreenRhi;
    std::unique_ptr<render::TexturePool> texturePool;
    std::unique_ptr<render::Compositor> compositor;
    render::ScopeAnalyzer analyzer;

    while (!stopToken.stop_requested()) {
        std::shared_ptr<const render::RenderFrameDescriptor> desc;
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            queueCv_.wait(lock, stopToken, [this]() { return pendingDescriptor_ != nullptr; });
            if (stopToken.stop_requested()) {
                break;
            }
            desc = std::move(pendingDescriptor_);
            pendingDescriptor_.reset();
        }

        if (!desc || !panelVisible_.load(std::memory_order_acquire)) {
            continue;
        }

        if (!compositor) {
            auto rhiRes = render::RhiContext::createOffscreen();
            if (!rhiRes) {
                continue;
            }
            offscreenRhi = std::move(rhiRes.value());
            texturePool =
                std::make_unique<render::TexturePool>(offscreenRhi->rhi(), 16ULL * 1024ULL * 1024ULL);
            compositor = std::make_unique<render::Compositor>(*offscreenRhi, *texturePool);
        }

        auto scopeRes = analyzer.analyzeDescriptorOffscreen(*compositor, *desc);
        if (!scopeRes || stopToken.stop_requested()) {
            continue;
        }

        auto dataPtr = std::make_shared<render::ScopeFrameData>(std::move(scopeRes.value()));
        QVariantList wf = packSparseDensityGrid(dataPtr->waveformLuma,
                                                render::ScopeFrameData::kWaveformWidth,
                                                render::ScopeFrameData::kWaveformHeight,
                                                128U,
                                                96U);
        QVariantList pr = packSparseDensityGrid(dataPtr->paradeR,
                                                render::ScopeFrameData::kParadeChannelWidth,
                                                render::ScopeFrameData::kParadeHeight,
                                                64U,
                                                96U);
        QVariantList pg = packSparseDensityGrid(dataPtr->paradeG,
                                                render::ScopeFrameData::kParadeChannelWidth,
                                                render::ScopeFrameData::kParadeHeight,
                                                64U,
                                                96U);
        QVariantList pb = packSparseDensityGrid(dataPtr->paradeB,
                                                render::ScopeFrameData::kParadeChannelWidth,
                                                render::ScopeFrameData::kParadeHeight,
                                                64U,
                                                96U);
        QVariantList vs = packSparseDensityGrid(dataPtr->vectorscope,
                                                render::ScopeFrameData::kVectorscopeSize,
                                                render::ScopeFrameData::kVectorscopeSize,
                                                112U,
                                                112U);
        QVariantList hr = packHistogram128(dataPtr->histNormR);
        QVariantList hg = packHistogram128(dataPtr->histNormG);
        QVariantList hb = packHistogram128(dataPtr->histNormB);
        QVariantList hl = packHistogram128(dataPtr->histNormLuma);

        {
            std::lock_guard<std::mutex> lock(dataMutex_);
            latestScopeData_ = std::move(dataPtr);
            waveformTrace_ = std::move(wf);
            paradeTraceR_ = std::move(pr);
            paradeTraceG_ = std::move(pg);
            paradeTraceB_ = std::move(pb);
            vectorscopeTrace_ = std::move(vs);
            histR_ = std::move(hr);
            histG_ = std::move(hg);
            histB_ = std::move(hb);
            histLuma_ = std::move(hl);
        }

        evaluatedFramesCount_.fetch_add(1U, std::memory_order_acq_rel);
        revision_.fetch_add(1U, std::memory_order_acq_rel);

        QMetaObject::invokeMethod(
            this,
            [self]() {
                if (self) {
                    Q_EMIT self->scopesUpdated();
                }
            },
            Qt::QueuedConnection);
    }

    compositor.reset();
    texturePool.reset();
    offscreenRhi.reset();
}

} // namespace cutpro::app
