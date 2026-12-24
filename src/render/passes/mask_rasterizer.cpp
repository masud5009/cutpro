#include <cutpro/render/passes/mask_rasterizer.h>

#include <cutpro/core/model/mask_ops.h>

#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace cutpro::render {

namespace {

struct EvaluatedSingleMask {
    core::MaskShapeType shapeType = core::MaskShapeType::Rectangle;
    core::MaskCombineMode combineMode = core::MaskCombineMode::Add;
    bool inverted = false;
    core::RectF rect{};
    core::BezierPath path{};
    float featherScaledPx = 0.0f;
    float expansionScaledPx = 0.0f;
    float opacity01 = 1.0f;
};

void appendPod(std::string& key, const auto& val) {
    const auto* ptr = reinterpret_cast<const char*>(&val);
    key.append(ptr, sizeof(val));
}

[[nodiscard]] std::int32_t quantCoord(float v) noexcept {
    if (!std::isfinite(v)) {
        return 0;
    }
    return static_cast<std::int32_t>(std::llround(std::clamp(v, -16.0f, 16.0f) * 32768.0f));
}

[[nodiscard]] std::string buildEvaluatedMaskCacheKey(
    std::uint32_t w,
    std::uint32_t h,
    std::span<const EvaluatedSingleMask> evalMasks) {
    std::string key;
    key.reserve(16U + evalMasks.size() * 64U);
    appendPod(key, w);
    appendPod(key, h);
    const auto count = static_cast<std::uint32_t>(evalMasks.size());
    appendPod(key, count);

    for (const EvaluatedSingleMask& m : evalMasks) {
        appendPod(key, m.shapeType);
        appendPod(key, m.combineMode);
        const std::uint8_t invByte = m.inverted ? 1U : 0U;
        appendPod(key, invByte);
        appendPod(key, quantCoord(m.featherScaledPx * 0.01f));
        appendPod(key, quantCoord(m.expansionScaledPx * 0.01f));
        appendPod(key, quantCoord(m.opacity01));

        if (m.shapeType == core::MaskShapeType::BezierPath) {
            const std::uint8_t closedByte = m.path.closed ? 1U : 0U;
            appendPod(key, closedByte);
            const auto vCount = static_cast<std::uint32_t>(m.path.vertices.size());
            appendPod(key, vCount);
            for (const core::BezierVertex& v : m.path.vertices) {
                appendPod(key, quantCoord(v.position.x));
                appendPod(key, quantCoord(v.position.y));
                appendPod(key, quantCoord(v.inTangent.x));
                appendPod(key, quantCoord(v.inTangent.y));
                appendPod(key, quantCoord(v.outTangent.x));
                appendPod(key, quantCoord(v.outTangent.y));
            }
        } else {
            appendPod(key, quantCoord(m.rect.x));
            appendPod(key, quantCoord(m.rect.y));
            appendPod(key, quantCoord(m.rect.width));
            appendPod(key, quantCoord(m.rect.height));
        }
    }
    return key;
}

// `O(W * H)` sliding-window 1D horizontal + vertical box blur pass (radius-independent cost!).
void boxBlurPass1DHorizontal(const std::uint8_t* src,
                             std::uint8_t* dst,
                             std::uint32_t w,
                             std::uint32_t h,
                             int radius) noexcept {
    const int diam = 2 * radius + 1;
    const int maxIdx = static_cast<int>(w) - 1;

    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint8_t* rowSrc = src + static_cast<std::size_t>(y) * w;
        std::uint8_t* rowDst = dst + static_cast<std::size_t>(y) * w;

        int sum = 0;
        for (int k = -radius; k <= radius; ++k) {
            const int sx = std::clamp(k, 0, maxIdx);
            sum += static_cast<int>(rowSrc[sx]);
        }

        for (int x = 0; x <= maxIdx; ++x) {
            rowDst[x] = static_cast<std::uint8_t>((sum + diam / 2) / diam);
            const int outX = std::clamp(x - radius, 0, maxIdx);
            const int inX = std::clamp(x + radius + 1, 0, maxIdx);
            sum += static_cast<int>(rowSrc[inX]) - static_cast<int>(rowSrc[outX]);
        }
    }
}

void boxBlurPass1DVertical(const std::uint8_t* src,
                           std::uint8_t* dst,
                           std::uint32_t w,
                           std::uint32_t h,
                           int radius) noexcept {
    const int diam = 2 * radius + 1;
    const int maxY = static_cast<int>(h) - 1;
    const auto stride = static_cast<std::size_t>(w);

    for (std::uint32_t x = 0; x < w; ++x) {
        int sum = 0;
        for (int k = -radius; k <= radius; ++k) {
            const int sy = std::clamp(k, 0, maxY);
            sum += static_cast<int>(src[static_cast<std::size_t>(sy) * stride + x]);
        }

        for (int y = 0; y <= maxY; ++y) {
            dst[static_cast<std::size_t>(y) * stride + x] =
                static_cast<std::uint8_t>((sum + diam / 2) / diam);
            const int outY = std::clamp(y - radius, 0, maxY);
            const int inY = std::clamp(y + radius + 1, 0, maxY);
            sum += static_cast<int>(src[static_cast<std::size_t>(inY) * stride + x]) -
                   static_cast<int>(src[static_cast<std::size_t>(outY) * stride + x]);
        }
    }
}

void applyThreePassSeparableFeather(std::vector<std::uint8_t>& buf,
                                    std::vector<std::uint8_t>& scratch,
                                    std::uint32_t w,
                                    std::uint32_t h,
                                    float featherScaledPx) {
    if (featherScaledPx < 0.5f || w < 2U || h < 2U) {
        return;
    }
    const int maxAllowedRadius =
        std::max(1, static_cast<int>(std::min(w, h)) / 2);
    const int radius = std::clamp(
        static_cast<int>(std::llround(featherScaledPx * 0.45f)), 1, maxAllowedRadius);

    scratch.resize(buf.size());
    for (int pass = 0; pass < 3; ++pass) {
        boxBlurPass1DHorizontal(buf.data(), scratch.data(), w, h, radius);
        boxBlurPass1DVertical(scratch.data(), buf.data(), w, h, radius);
    }
}

void rasterizeShapeWithExpansion(const EvaluatedSingleMask& m,
                                 std::uint32_t w,
                                 std::uint32_t h,
                                 std::vector<std::uint8_t>& outAlpha,
                                 std::vector<std::uint8_t>& scratchBuf) {
    const std::size_t pixelCount = static_cast<std::size_t>(w) * h;
    outAlpha.assign(pixelCount, 0U);

    const auto wf = static_cast<qreal>(w);
    const auto hf = static_cast<qreal>(h);

    QPainterPath qpath;
    qpath.setFillRule(Qt::WindingFill);
    bool isClosedShape = true;

    if (m.shapeType == core::MaskShapeType::Rectangle) {
        qpath.addRect(static_cast<qreal>(m.rect.x) * wf,
                      static_cast<qreal>(m.rect.y) * hf,
                      static_cast<qreal>(m.rect.width) * wf,
                      static_cast<qreal>(m.rect.height) * hf);
    } else if (m.shapeType == core::MaskShapeType::Ellipse) {
        qpath.addEllipse(QRectF(static_cast<qreal>(m.rect.x) * wf,
                                static_cast<qreal>(m.rect.y) * hf,
                                static_cast<qreal>(m.rect.width) * wf,
                                static_cast<qreal>(m.rect.height) * hf));
    } else {
        const auto& verts = m.path.vertices;
        if (verts.size() < 2U) {
            applyThreePassSeparableFeather(outAlpha, scratchBuf, w, h, m.featherScaledPx);
            return;
        }
        isClosedShape = m.path.closed;
        qpath.moveTo(static_cast<qreal>(verts[0].position.x) * wf,
                     static_cast<qreal>(verts[0].position.y) * hf);

        const std::size_t n = verts.size();
        const std::size_t segCount = isClosedShape ? n : (n - 1U);
        for (std::size_t i = 0; i < segCount; ++i) {
            const core::BezierVertex& v0 = verts[i];
            const core::BezierVertex& v1 = verts[(i + 1U) % n];

            const bool isStraight =
                std::abs(v0.outTangent.x) <= 1e-6f && std::abs(v0.outTangent.y) <= 1e-6f &&
                std::abs(v1.inTangent.x) <= 1e-6f && std::abs(v1.inTangent.y) <= 1e-6f;
            if (isStraight) {
                qpath.lineTo(static_cast<qreal>(v1.position.x) * wf,
                             static_cast<qreal>(v1.position.y) * hf);
            } else {
                const qreal c1x = static_cast<qreal>(v0.position.x + v0.outTangent.x) * wf;
                const qreal c1y = static_cast<qreal>(v0.position.y + v0.outTangent.y) * hf;
                const qreal c2x = static_cast<qreal>(v1.position.x + v1.inTangent.x) * wf;
                const qreal c2y = static_cast<qreal>(v1.position.y + v1.inTangent.y) * hf;
                const qreal ex = static_cast<qreal>(v1.position.x) * wf;
                const qreal ey = static_cast<qreal>(v1.position.y) * hf;
                qpath.cubicTo(c1x, c1y, c2x, c2y, ex, ey);
            }
        }
        if (isClosedShape) {
            qpath.closeSubpath();
        }
    }

    QImage grayImg(static_cast<int>(w), static_cast<int>(h), QImage::Format_Grayscale8);
    grayImg.fill(0);

    {
        QPainter painter(&grayImg);
        painter.setRenderHint(QPainter::Antialiasing, true);

        if (isClosedShape) {
            painter.fillPath(qpath, QColor(255, 255, 255));
            if (m.expansionScaledPx > 0.15f) {
                // Minkowski Dilation: union with circular brush of radius `expansionScaledPx`
                QPen dilatePen(QColor(255, 255, 255),
                               static_cast<qreal>(2.0f * m.expansionScaledPx),
                               Qt::SolidLine,
                               Qt::RoundCap,
                               Qt::RoundJoin);
                painter.strokePath(qpath, dilatePen);
            } else if (m.expansionScaledPx < -0.15f) {
                // Minkowski Erosion: subtract circular boundary band of radius `|expansionScaledPx|`
                QPen erodePen(QColor(0, 0, 0),
                              static_cast<qreal>(2.0f * std::abs(m.expansionScaledPx)),
                              Qt::SolidLine,
                              Qt::RoundCap,
                              Qt::RoundJoin);
                painter.strokePath(qpath, erodePen);
            }
        } else {
            // Open Bezier spline mask: render as round-capped stroke!
            const qreal strokeW = std::max<qreal>(
                2.0, static_cast<qreal>(6.0f + 2.0f * m.expansionScaledPx));
            QPen openPen(QColor(255, 255, 255), strokeW, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            painter.strokePath(qpath, openPen);
        }
    }

    for (std::uint32_t y = 0; y < h; ++y) {
        std::memcpy(outAlpha.data() + static_cast<std::size_t>(y) * w,
                    grayImg.constScanLine(static_cast<int>(y)),
                    w);
    }

    applyThreePassSeparableFeather(outAlpha, scratchBuf, w, h, m.featherScaledPx);
}

} // namespace

MaskRasterizer::MaskRasterizer(std::size_t maxCacheBytes)
    : maxCacheBytes_(std::max<std::size_t>(64ULL * 1024ULL, maxCacheBytes)) {}

void MaskRasterizer::setMaxCacheBytes(std::size_t maxBytes) {
    std::scoped_lock lock(mutex_);
    maxCacheBytes_ = std::max<std::size_t>(4096ULL, maxBytes);
    evictToBudgetLocked(0U);
}

std::size_t MaskRasterizer::maxCacheBytes() const {
    std::scoped_lock lock(mutex_);
    return maxCacheBytes_;
}

std::size_t MaskRasterizer::usedCacheBytes() const {
    std::scoped_lock lock(mutex_);
    return usedCacheBytes_;
}

std::size_t MaskRasterizer::cachedEntryCount() const {
    std::scoped_lock lock(mutex_);
    return lru_.size();
}

std::uint64_t MaskRasterizer::cacheHitCount() const {
    std::scoped_lock lock(mutex_);
    return hitCount_;
}

std::uint64_t MaskRasterizer::cacheMissCount() const {
    std::scoped_lock lock(mutex_);
    return missCount_;
}

void MaskRasterizer::clearCache() {
    std::scoped_lock lock(mutex_);
    map_.clear();
    lru_.clear();
    usedCacheBytes_ = 0;
}

void MaskRasterizer::evictToBudgetLocked(std::size_t incomingBytes) {
    while (!lru_.empty() && (usedCacheBytes_ + incomingBytes > maxCacheBytes_)) {
        const CacheEntry& tail = lru_.back();
        usedCacheBytes_ =
            (usedCacheBytes_ >= tail.byteSize) ? (usedCacheBytes_ - tail.byteSize) : 0U;
        map_.erase(tail.key);
        lru_.pop_back();
    }
}

std::shared_ptr<const R8MattePlane> MaskRasterizer::rasterizeCombined(
    std::span<const core::Mask> masks,
    const core::RationalTime& clipLocalTime,
    std::uint32_t targetWidth,
    std::uint32_t targetHeight) {
    if (targetWidth == 0 || targetHeight == 0 || !core::hasEnabledMasks(masks)) {
        return nullptr;
    }

    const std::uint32_t safeW = std::clamp<std::uint32_t>(targetWidth, 2U, 4096U);
    const std::uint32_t safeH = std::clamp<std::uint32_t>(targetHeight, 2U, 4096U);
    const float refScale = static_cast<float>(safeH) / 1080.0f;

    std::vector<EvaluatedSingleMask> evalList;
    evalList.reserve(masks.size());
    for (const core::Mask& m : masks) {
        if (!m.enabled) {
            continue;
        }
        EvaluatedSingleMask em;
        em.shapeType = m.shapeType;
        em.combineMode = m.combineMode;
        em.inverted = m.inverted;
        em.featherScaledPx = std::max(0.0f, m.feather.evaluate(clipLocalTime)) * refScale;
        em.expansionScaledPx =
            std::clamp(m.expansion.evaluate(clipLocalTime), -400.0f, 400.0f) * refScale;
        em.opacity01 = std::clamp(m.opacity.evaluate(clipLocalTime), 0.0f, 1.0f);

        if (m.shapeType == core::MaskShapeType::BezierPath) {
            em.path = m.path.evaluate(clipLocalTime);
        } else {
            em.rect = m.rect.evaluate(clipLocalTime);
        }
        evalList.push_back(std::move(em));
    }

    if (evalList.empty()) {
        return nullptr;
    }

    std::string cacheKey = buildEvaluatedMaskCacheKey(safeW, safeH, evalList);

    {
        std::scoped_lock lock(mutex_);
        if (const auto it = map_.find(cacheKey); it != map_.end()) {
            lru_.splice(lru_.begin(), lru_, it->second);
            ++hitCount_;
            return it->second->plane;
        }
    }

    // Cache miss: rasterize & combine in floating-point `[0..1]`, then pack into `R8MattePlane`
    const std::size_t pixelCount = static_cast<std::size_t>(safeW) * safeH;
    std::vector<float> accum(pixelCount, 0.0f);
    std::vector<std::uint8_t> singleAlpha;
    std::vector<std::uint8_t> blurScratch;

    constexpr float kInv255 = 1.0f / 255.0f;
    for (std::size_t mIdx = 0; mIdx < evalList.size(); ++mIdx) {
        const EvaluatedSingleMask& em = evalList[mIdx];
        rasterizeShapeWithExpansion(em, safeW, safeH, singleAlpha, blurScratch);

        for (std::size_t p = 0; p < pixelCount; ++p) {
            float v = static_cast<float>(singleAlpha[p]) * kInv255;
            if (em.inverted) {
                v = 1.0f - v;
            }
            const float mVal = std::clamp(v * em.opacity01, 0.0f, 1.0f);

            if (mIdx == 0U) {
                if (em.combineMode == core::MaskCombineMode::Subtract) {
                    accum[p] = 1.0f - mVal;
                } else {
                    accum[p] = mVal;
                }
            } else {
                switch (em.combineMode) {
                    case core::MaskCombineMode::Add:
                        accum[p] = 1.0f - (1.0f - accum[p]) * (1.0f - mVal);
                        break;
                    case core::MaskCombineMode::Subtract:
                        accum[p] = accum[p] * (1.0f - mVal);
                        break;
                    case core::MaskCombineMode::Intersect:
                        accum[p] = accum[p] * mVal;
                        break;
                }
            }
        }
    }

    auto plane = std::make_shared<R8MattePlane>();
    plane->width = safeW;
    plane->height = safeH;
    plane->strideBytes = safeW;
    plane->r8Pixels.resize(pixelCount);
    for (std::size_t p = 0; p < pixelCount; ++p) {
        plane->r8Pixels[p] = static_cast<std::uint8_t>(
            std::clamp(std::llround(accum[p] * 255.0f), 0LL, 255LL));
    }

    const std::size_t planeBytes = plane->r8Pixels.size();
    {
        std::scoped_lock lock(mutex_);
        ++missCount_;
        if (const auto raceIt = map_.find(cacheKey); raceIt != map_.end()) {
            lru_.splice(lru_.begin(), lru_, raceIt->second);
            return raceIt->second->plane;
        }
        if (planeBytes <= maxCacheBytes_) {
            evictToBudgetLocked(planeBytes);
            lru_.push_front(CacheEntry{cacheKey, plane, planeBytes});
            map_.emplace(std::move(cacheKey), lru_.begin());
            usedCacheBytes_ += planeBytes;
        }
    }

    return plane;
}

MaskRasterizer& sharedMaskRasterizer() {
    static MaskRasterizer sInstance;
    return sInstance;
}

} // namespace cutpro::render
