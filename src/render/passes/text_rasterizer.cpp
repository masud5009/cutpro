#include <cutpro/render/passes/text_rasterizer.h>

#include <cutpro/render/rhi/rhi_context.h>

#include <QtCore/QPointF>
#include <QtCore/QRectF>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTextBoundaryFinder>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QFontMetricsF>
#include <QtGui/QGlyphRun>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtGui/QRawFont>
#include <QtGui/QTextCharFormat>
#include <QtGui/QTextLayout>
#include <QtGui/QTextOption>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>
#include <vector>

namespace cutpro::render {

namespace {

[[nodiscard]] QColor toQColor(const core::ColorRGBA& c) noexcept {
    return QColor::fromRgbF(std::clamp(c.r, 0.0f, 1.0f),
                            std::clamp(c.g, 0.0f, 1.0f),
                            std::clamp(c.b, 0.0f, 1.0f),
                            std::clamp(c.a, 0.0f, 1.0f));
}

[[nodiscard]] int countGraphemes(const QString& str) {
    if (str.isEmpty()) {
        return 0;
    }
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, str);
    int count = 0;
    while (finder.toNextBoundary() != -1) {
        ++count;
    }
    return std::max(1, count);
}

[[nodiscard]] QString sliceGraphemes(const QString& str, int visibleGraphemes) {
    if (visibleGraphemes <= 0 || str.isEmpty()) {
        return {};
    }
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, str);
    int seen = 0;
    qsizetype cutPos = str.size();
    while (true) {
        const qsizetype pos = finder.toNextBoundary();
        if (pos == -1) {
            break;
        }
        ++seen;
        if (seen >= visibleGraphemes) {
            cutPos = pos;
            break;
        }
    }
    return str.left(cutPos);
}

// Fast 2-pass separable box blur on an `Alpha8` mask image for soft drop shadows
void blurAlpha8InPlace(QImage& alphaImg, int radius) {
    if (radius <= 0 || alphaImg.width() < 2 || alphaImg.height() < 2) {
        return;
    }
    const int w = alphaImg.width();
    const int h = alphaImg.height();
    const int r = std::min(radius, 32);
    const int kernel = 2 * r + 1;

    std::vector<std::uint8_t> temp(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0U);

    // Horizontal pass
    for (int y = 0; y < h; ++y) {
        const std::uint8_t* srcRow = alphaImg.constScanLine(y);
        std::uint8_t* dstRow = temp.data() + static_cast<std::size_t>(y) * w;
        int sum = 0;
        for (int k = -r; k <= r; ++k) {
            sum += srcRow[std::clamp(k, 0, w - 1)];
        }
        for (int x = 0; x < w; ++x) {
            dstRow[x] = static_cast<std::uint8_t>(sum / kernel);
            const int removeIdx = std::clamp(x - r, 0, w - 1);
            const int addIdx = std::clamp(x + r + 1, 0, w - 1);
            sum += static_cast<int>(srcRow[addIdx]) - static_cast<int>(srcRow[removeIdx]);
        }
    }

    // Vertical pass
    for (int x = 0; x < w; ++x) {
        int sum = 0;
        for (int k = -r; k <= r; ++k) {
            sum += temp[static_cast<std::size_t>(std::clamp(k, 0, h - 1)) * w + x];
        }
        for (int y = 0; y < h; ++y) {
            alphaImg.scanLine(y)[x] = static_cast<std::uint8_t>(sum / kernel);
            const int removeIdx = std::clamp(y - r, 0, h - 1);
            const int addIdx = std::clamp(y + r + 1, 0, h - 1);
            sum += static_cast<int>(temp[static_cast<std::size_t>(addIdx) * w + x]) -
                   static_cast<int>(temp[static_cast<std::size_t>(removeIdx) * w + x]);
        }
    }
}

[[nodiscard]] int findActiveCaptionWordIndex(const core::CaptionSegment& seg,
                                             const core::RationalTime& localTime) noexcept {
    if (seg.words.empty() || !localTime.isValid()) {
        return -1;
    }
    const double tSec = std::max(0.0, localTime.toSecondsDouble());
    for (std::size_t i = 0; i < seg.words.size(); ++i) {
        const double wStart = seg.words[i].startOffset.toSecondsDouble();
        const double wEnd = wStart + std::max(0.001, seg.words[i].duration.toSecondsDouble());
        if (tSec >= wStart - 1e-4 && tSec < wEnd) {
            return static_cast<int>(i);
        }
    }
    // Bridge tiny natural micro-gaps (< 150ms) between adjacent spoken words smoothly
    for (std::size_t i = 0; i < seg.words.size(); ++i) {
        const double wStart = seg.words[i].startOffset.toSecondsDouble();
        const double wEnd = wStart + std::max(0.001, seg.words[i].duration.toSecondsDouble());
        const double nextStart = (i + 1 < seg.words.size())
                                     ? seg.words[i + 1].startOffset.toSecondsDouble()
                                     : (wEnd + 1.0);
        if (tSec >= wEnd && tSec < nextStart && (tSec - wEnd) <= 0.15) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

struct ParagraphWordSpan {
    int paragraphIndex = -1;
    qsizetype utf16Start = 0;
    qsizetype utf16Length = 0;
};

[[nodiscard]] ParagraphWordSpan locateWordSpanInParagraphs(
    const QStringList& paragraphs,
    const std::vector<core::TimedWord>& words,
    int targetWordIndex) {
    if (targetWordIndex < 0 || static_cast<std::size_t>(targetWordIndex) >= words.size()) {
        return {};
    }

    // Walk non-whitespace word tokens across `paragraphs` in reading order so multi-line cues
    // and complex scripts (Bangla, Indic, Emoji) map deterministically to UTF-16 `QTextLayout` indices.
    int currentWordIdx = 0;
    for (qsizetype pIdx = 0; pIdx < paragraphs.size(); ++pIdx) {
        const QString& para = paragraphs[pIdx];
        qsizetype pos = 0;
        while (pos < para.size()) {
            while (pos < para.size() && para[pos].isSpace()) {
                ++pos;
            }
            const qsizetype start = pos;
            while (pos < para.size() && !para[pos].isSpace()) {
                ++pos;
            }
            if (pos > start) {
                if (currentWordIdx == targetWordIndex) {
                    return ParagraphWordSpan{
                        .paragraphIndex = static_cast<int>(pIdx),
                        .utf16Start = start,
                        .utf16Length = pos - start,
                    };
                }
                ++currentWordIdx;
            }
        }
    }
    return {};
}

[[nodiscard]] std::string buildCacheKey(const core::CaptionStyle& st,
                                        const QString& visibleText,
                                        int activeWordIdx,
                                        std::uint32_t targetW,
                                        std::uint32_t targetH) {
    std::ostringstream oss;
    oss << targetW << 'x' << targetH << '|' << st.fontFamily << '|'
        << std::round(st.fontSize * 100.0f) << '|' << st.bold << st.italic
        << static_cast<int>(st.alignment) << '|' << std::round(st.letterSpacing * 100.0f) << '|'
        << std::round(st.lineHeight * 100.0f) << '|' << st.fillColor.r << ',' << st.fillColor.g
        << ',' << st.fillColor.b << ',' << st.fillColor.a << '|' << st.strokeEnabled << ':'
        << st.strokeColor.r << ',' << st.strokeColor.g << ',' << st.strokeColor.b << ','
        << st.strokeColor.a << ':' << std::round(st.strokeWidth * 100.0f) << '|'
        << st.shadow.enabled << ':' << st.shadow.color.r << ',' << st.shadow.color.g << ','
        << st.shadow.color.b << ',' << st.shadow.color.a << ':'
        << std::round(st.shadow.offsetX * 10.0f) << ',' << std::round(st.shadow.offsetY * 10.0f)
        << ',' << std::round(st.shadow.blurRadius * 10.0f) << '|' << st.backgroundBox.enabled
        << ':' << st.backgroundBox.color.r << ',' << st.backgroundBox.color.g << ','
        << st.backgroundBox.color.b << ',' << st.backgroundBox.color.a << ':'
        << std::round(st.backgroundBox.paddingX * 10.0f) << ','
        << std::round(st.backgroundBox.paddingY * 10.0f) << ','
        << std::round(st.backgroundBox.cornerRadius * 10.0f) << '|'
        << st.backgroundColor.a << "|wh:" << activeWordIdx << ':' << st.wordHighlightEnabled
        << ':' << st.highlightColor.r << ',' << st.highlightColor.g << ',' << st.highlightColor.b
        << ',' << st.highlightColor.a << ':' << st.wordHighlightPillEnabled << ':'
        << st.wordHighlightPillColor.r << ',' << st.wordHighlightPillColor.g << ','
        << st.wordHighlightPillColor.b << ',' << st.wordHighlightPillColor.a << '|'
        << visibleText.toUtf8().toStdString();
    return oss.str();
}

} // namespace

TextRasterizer::TextRasterizer(std::size_t maxCacheBytes) : maxBytes_(maxCacheBytes) {}

void TextRasterizer::setMaxBytes(std::size_t maxBytes) {
    std::scoped_lock lock(mutex_);
    maxBytes_ = maxBytes;
    evictUntilFitsLocked(0);
}

void TextRasterizer::clear() {
    std::scoped_lock lock(mutex_);
    cache_.clear();
    lruKeys_.clear();
    usedBytes_ = 0;
}

std::size_t TextRasterizer::maxBytes() const {
    std::scoped_lock lock(mutex_);
    return maxBytes_;
}

std::size_t TextRasterizer::usedBytes() const {
    std::scoped_lock lock(mutex_);
    return usedBytes_;
}

std::size_t TextRasterizer::entryCount() const {
    std::scoped_lock lock(mutex_);
    return cache_.size();
}

std::uint64_t TextRasterizer::hitCount() const {
    std::scoped_lock lock(mutex_);
    return hits_;
}

std::uint64_t TextRasterizer::missCount() const {
    std::scoped_lock lock(mutex_);
    return misses_;
}

std::uint64_t TextRasterizer::evictionCount() const {
    std::scoped_lock lock(mutex_);
    return evictions_;
}

void TextRasterizer::evictUntilFitsLocked(std::size_t incomingBytes) {
    while (!lruKeys_.empty() && (usedBytes_ + incomingBytes > maxBytes_)) {
        const std::string oldestKey = lruKeys_.back();
        lruKeys_.pop_back();
        if (const auto it = cache_.find(oldestKey); it != cache_.end()) {
            usedBytes_ -= std::min(usedBytes_, it->second.frame->byteSize());
            cache_.erase(it);
            ++evictions_;
        }
    }
}

std::shared_ptr<const RgbaImageFrame> TextRasterizer::rasterize(
    const core::TextClipSource& source,
    float visibleCharRatio,
    std::uint32_t targetCanvasWidth,
    std::uint32_t targetCanvasHeight,
    std::optional<core::RationalTime> clipLocalTime) {
    if (source.text.empty() || targetCanvasWidth < 2 || targetCanvasHeight < 2) {
        return nullptr;
    }

    ensureGuiPlatformInitialized();

    const QString fullText = QString::fromUtf8(
        source.text.data(), static_cast<qsizetype>(source.text.size()));
    const float clampedRatio = std::clamp(visibleCharRatio, 0.0f, 1.0f);
    if (clampedRatio <= 0.0f) {
        return nullptr;
    }

    QString visibleText = fullText;
    if (clampedRatio < 0.9999f) {
        const int totalGraphemes = countGraphemes(fullText);
        const int keepGraphemes =
            static_cast<int>(std::round(static_cast<double>(totalGraphemes) * clampedRatio));
        if (keepGraphemes <= 0) {
            return nullptr;
        }
        visibleText = sliceGraphemes(fullText, keepGraphemes);
    }
    if (visibleText.isEmpty()) {
        return nullptr;
    }

    const core::CaptionStyle& st = source.style;
    const bool highlightRequested =
        (st.wordHighlightEnabled ||
         (source.captionData.has_value() && source.captionData->style.wordHighlightEnabled)) &&
        source.captionData.has_value() && !source.captionData->words.empty() &&
        clipLocalTime.has_value();

    const int activeWordIdx = highlightRequested
                                  ? findActiveCaptionWordIndex(*source.captionData, *clipLocalTime)
                                  : -1;

    const std::string key =
        buildCacheKey(st, visibleText, activeWordIdx, targetCanvasWidth, targetCanvasHeight);

    {
        std::scoped_lock lock(mutex_);
        if (const auto it = cache_.find(key); it != cache_.end()) {
            lruKeys_.splice(lruKeys_.begin(), lruKeys_, it->second.lruIt);
            ++hits_;
            return it->second.frame;
        }
        ++misses_;
    }

    const float scaleK = static_cast<float>(targetCanvasHeight) / 1080.0f;
    const float pixelFontSize = std::clamp(st.fontSize * scaleK, 6.0f, 600.0f);
    const double maxWrapWidth = std::max(32.0, static_cast<double>(targetCanvasWidth) * 0.88);

    QFont font(QString::fromUtf8(st.fontFamily.empty() ? "Segoe UI" : st.fontFamily.c_str()));
    font.setPixelSize(std::max(6, static_cast<int>(std::lround(pixelFontSize))));
    font.setBold(st.bold);
    font.setItalic(st.italic);
    if (std::abs(st.letterSpacing) > 1e-3f) {
        font.setLetterSpacing(QFont::AbsoluteSpacing,
                              static_cast<qreal>(st.letterSpacing * scaleK));
    }

    QTextOption textOpt;
    textOpt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    switch (st.alignment) {
        case core::TextAlignment::Left:
            textOpt.setAlignment(Qt::AlignLeft);
            break;
        case core::TextAlignment::Right:
            textOpt.setAlignment(Qt::AlignRight);
            break;
        case core::TextAlignment::Center:
        default:
            textOpt.setAlignment(Qt::AlignHCenter);
            break;
    }

    const QFontMetricsF fm(font);
    const double lineHeightFactor = std::clamp(static_cast<double>(st.lineHeight), 0.75, 3.0);
    const double lineAdvance = std::max(4.0, fm.height() * lineHeightFactor);

    const QStringList paragraphs = visibleText.split(QLatin1Char('\n'));
    const ParagraphWordSpan activeSpan =
        (activeWordIdx >= 0 && source.captionData.has_value())
            ? locateWordSpanInParagraphs(paragraphs, source.captionData->words, activeWordIdx)
            : ParagraphWordSpan{};

    std::vector<std::unique_ptr<QTextLayout>> layouts;
    layouts.reserve(static_cast<std::size_t>(paragraphs.size()));

    // First pass: measure natural unwrapped/wrapped text block width & height
    double maxNaturalLineWidth = 0.0;
    for (const QString& para : paragraphs) {
        auto layout = std::make_unique<QTextLayout>(para.isEmpty() ? QStringLiteral(" ") : para, font);
        layout->setTextOption(textOpt);
        layout->beginLayout();
        while (true) {
            QTextLine line = layout->createLine();
            if (!line.isValid()) {
                break;
            }
            line.setLineWidth(maxWrapWidth);
            maxNaturalLineWidth = std::max(maxNaturalLineWidth, line.naturalTextWidth());
        }
        layout->endLayout();
        layouts.push_back(std::move(layout));
    }

    const double blockWidth = std::clamp(std::ceil(maxNaturalLineWidth) + 4.0, 8.0, maxWrapWidth);

    // Second pass: position lines cleanly inside `blockWidth` and apply HarfBuzz-safe active-word
    // foreground `QTextLayout::FormatRange` when word highlighting is active!
    double cursorY = 0.0;
    QRectF inkUnion;
    for (std::size_t pIdx = 0; pIdx < layouts.size(); ++pIdx) {
        const QString& para = paragraphs[static_cast<qsizetype>(pIdx)];
        auto layout = std::make_unique<QTextLayout>(para, font);
        layout->setTextOption(textOpt);

        if (activeSpan.paragraphIndex == static_cast<int>(pIdx) && activeSpan.utf16Length > 0) {
            QTextLayout::FormatRange wordRange;
            wordRange.start = static_cast<int>(activeSpan.utf16Start);
            wordRange.length = static_cast<int>(activeSpan.utf16Length);
            wordRange.format.setForeground(toQColor(st.highlightColor));
            layout->setFormats({wordRange});
        }

        layout->beginLayout();
        int linesInPara = 0;
        while (true) {
            QTextLine line = layout->createLine();
            if (!line.isValid()) {
                break;
            }
            line.setLineWidth(blockWidth);
            line.setPosition(QPointF(0.0, cursorY));
            cursorY += lineAdvance;
            ++linesInPara;
        }
        layout->endLayout();
        if (linesInPara == 0) {
            cursorY += lineAdvance;
        } else {
            const QRectF br = layout->boundingRect();
            inkUnion = inkUnion.isEmpty() ? br : inkUnion.united(br);
        }
        layouts[pIdx] = std::move(layout);
    }

    const double textBlockH = std::max(8.0, std::max(cursorY, inkUnion.bottom()));
    const float strokePx = (st.strokeEnabled && st.strokeWidth > 0.0f) ? (st.strokeWidth * scaleK) : 0.0f;
    const bool hasBox = st.backgroundBox.enabled || (st.backgroundColor.a > 0.01f);
    const float boxPadX = hasBox ? std::max(4.0f, st.backgroundBox.paddingX * scaleK) : 0.0f;
    const float boxPadY = hasBox ? std::max(4.0f, st.backgroundBox.paddingY * scaleK) : 0.0f;
    const float boxRadius = hasBox ? std::max(0.0f, st.backgroundBox.cornerRadius * scaleK) : 0.0f;

    const float shadowBlurPx =
        st.shadow.enabled ? std::clamp(st.shadow.blurRadius * scaleK, 0.0f, 32.0f) : 0.0f;
    const float shadowOffX = st.shadow.enabled ? (st.shadow.offsetX * scaleK) : 0.0f;
    const float shadowOffY = st.shadow.enabled ? (st.shadow.offsetY * scaleK) : 0.0f;

    const bool hasWordPill =
        (activeSpan.paragraphIndex >= 0 && activeSpan.utf16Length > 0 &&
         st.wordHighlightPillEnabled && st.wordHighlightPillColor.a > 0.01f);
    const float wordPillPadX = hasWordPill ? std::max(3.0f, 8.0f * scaleK) : 0.0f;
    const float wordPillPadY = hasWordPill ? std::max(2.0f, 4.0f * scaleK) : 0.0f;
    const float wordPillRadius = hasWordPill ? std::max(2.0f, 8.0f * scaleK) : 0.0f;

    const double padLeft = std::ceil(
        std::max<double>(std::max(boxPadX, wordPillPadX),
                         strokePx + shadowBlurPx + std::max(0.0f, -shadowOffX)) +
        4.0);
    const double padRight = std::ceil(
        std::max<double>(std::max(boxPadX, wordPillPadX),
                         strokePx + shadowBlurPx + std::max(0.0f, shadowOffX)) +
        4.0);
    const double padTop = std::ceil(
        std::max<double>(std::max(boxPadY, wordPillPadY),
                         strokePx + shadowBlurPx + std::max(0.0f, -shadowOffY)) +
        4.0);
    const double padBottom = std::ceil(
        std::max<double>(std::max(boxPadY, wordPillPadY),
                         strokePx + shadowBlurPx + std::max(0.0f, shadowOffY)) +
        4.0);

    const int imgW = std::clamp(
        static_cast<int>(std::ceil(blockWidth + padLeft + padRight)), 4, 4096);
    const int imgH = std::clamp(
        static_cast<int>(std::ceil(textBlockH + padTop + padBottom)), 4, 4096);

    QImage surface(imgW, imgH, QImage::Format_RGBA8888_Premultiplied);
    surface.fill(Qt::transparent);

    const QPointF textOrigin(padLeft, padTop);

    // Helper building HarfBuzz-shaped glyph vector outline paths for stroke & shadow
    auto buildShapedGlyphPath = [&](const QPointF& origin) -> QPainterPath {
        QPainterPath fullPath;
        fullPath.setFillRule(Qt::WindingFill);
        for (const auto& layout : layouts) {
            const QList<QGlyphRun> runs = layout->glyphRuns();
            for (const QGlyphRun& run : runs) {
                const QRawFont rawFont = run.rawFont();
                const QList<quint32> indices = run.glyphIndexes();
                const QList<QPointF> positions = run.positions();
                const qsizetype n = std::min(indices.size(), positions.size());
                for (qsizetype i = 0; i < n; ++i) {
                    QPainterPath gp = rawFont.pathForGlyph(indices[i]);
                    gp.translate(origin + positions[i]);
                    fullPath.addPath(gp);
                }
            }
        }
        return fullPath;
    };

    QPainter painter(&surface);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    // 1. Rounded Background Box
    if (hasBox) {
        const core::ColorRGBA boxCol =
            st.backgroundBox.enabled ? st.backgroundBox.color : st.backgroundColor;
        const QRectF boxRect(padLeft - boxPadX,
                             padTop - boxPadY,
                             blockWidth + 2.0 * boxPadX,
                             textBlockH + 2.0 * boxPadY);
        painter.setPen(Qt::NoPen);
        painter.setBrush(toQColor(boxCol));
        painter.drawRoundedRect(boxRect, boxRadius, boxRadius);
    }

    // 1b. CapCut-Style Active Word Highlight Pill (using HarfBuzz-shaped `QTextLine::cursorToX`)
    if (hasWordPill &&
        static_cast<std::size_t>(activeSpan.paragraphIndex) < layouts.size()) {
        const QTextLayout& targetLayout =
            *layouts[static_cast<std::size_t>(activeSpan.paragraphIndex)];
        const QTextLine wordLine =
            targetLayout.lineForTextPosition(static_cast<int>(activeSpan.utf16Start));
        if (wordLine.isValid()) {
            const int endChar = std::min<int>(
                static_cast<int>(activeSpan.utf16Start + activeSpan.utf16Length),
                wordLine.textStart() + wordLine.textLength());
            const qreal x0 = wordLine.cursorToX(static_cast<int>(activeSpan.utf16Start));
            const qreal x1 = wordLine.cursorToX(endChar);
            const qreal leftX = textOrigin.x() + std::min(x0, x1) - wordPillPadX;
            const qreal spanW = std::max<qreal>(4.0, std::abs(x1 - x0)) + 2.0 * wordPillPadX;
            const qreal topY = textOrigin.y() + wordLine.y() - wordPillPadY;
            const qreal spanH = wordLine.height() + 2.0 * wordPillPadY;

            painter.setPen(Qt::NoPen);
            painter.setBrush(toQColor(st.wordHighlightPillColor));
            painter.drawRoundedRect(
                QRectF(leftX, topY, spanW, spanH), wordPillRadius, wordPillRadius);
        }
    }

    const bool needGlyphPath = (strokePx > 0.05f) || st.shadow.enabled;
    const QPainterPath glyphOutlinePath =
        needGlyphPath ? buildShapedGlyphPath(textOrigin) : QPainterPath{};

    // 2. Soft Drop Shadow (blurred Alpha8 mask tinted with `st.shadow.color`)
    if (st.shadow.enabled && st.shadow.color.a > 0.005f) {
        QImage shadowAlpha(imgW, imgH, QImage::Format_Alpha8);
        shadowAlpha.fill(0);
        {
            QPainter sp(&shadowAlpha);
            sp.setRenderHint(QPainter::Antialiasing, true);
            sp.setRenderHint(QPainter::TextAntialiasing, true);
            const QPointF shOrigin = textOrigin + QPointF(shadowOffX, shadowOffY);
            if (strokePx > 0.05f && !glyphOutlinePath.isEmpty()) {
                QPainterPath shifted = glyphOutlinePath.translated(shadowOffX, shadowOffY);
                QPen shPen(Qt::white, strokePx * 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
                sp.strokePath(shifted, shPen);
                sp.fillPath(shifted, Qt::white);
            } else {
                sp.setPen(Qt::white);
                for (const auto& layout : layouts) {
                    layout->draw(&sp, shOrigin);
                }
            }
        }

        const int blurRad = static_cast<int>(std::lround(shadowBlurPx));
        if (blurRad > 0) {
            blurAlpha8InPlace(shadowAlpha, blurRad);
        }

        QImage tintedShadow(imgW, imgH, QImage::Format_RGBA8888_Premultiplied);
        tintedShadow.fill(toQColor(st.shadow.color));
        {
            QPainter tp(&tintedShadow);
            tp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            tp.drawImage(0, 0, shadowAlpha);
        }
        painter.drawImage(0, 0, tintedShadow);
    }

    // 3. Vector Stroke (drawn UNDER glyph fill so stroke never eats into thin stems or Bangla matras)
    if (strokePx > 0.05f && !glyphOutlinePath.isEmpty()) {
        QPen strokePen(toQColor(st.strokeColor),
                       static_cast<qreal>(strokePx * 2.0f),
                       Qt::SolidLine,
                       Qt::RoundCap,
                       Qt::RoundJoin);
        painter.strokePath(glyphOutlinePath, strokePen);
    }

    // 4. Crisp Shaped Text Fill (`QTextLayout::draw` preserves color emoji & subpixel antialiasing)
    painter.setPen(toQColor(st.fillColor));
    for (const auto& layout : layouts) {
        layout->draw(&painter, textOrigin);
    }
    painter.end();

    auto outFrame = std::make_shared<RgbaImageFrame>();
    outFrame->width = static_cast<std::uint32_t>(imgW);
    outFrame->height = static_cast<std::uint32_t>(imgH);
    outFrame->strideBytes = static_cast<std::uint32_t>(imgW) * 4U;
    outFrame->referenceCanvasWidth = static_cast<float>(targetCanvasWidth);
    outFrame->referenceCanvasHeight = static_cast<float>(targetCanvasHeight);
    outFrame->premulRgbaPixels.resize(
        static_cast<std::size_t>(outFrame->strideBytes) * outFrame->height);

    for (int y = 0; y < imgH; ++y) {
        std::memcpy(outFrame->premulRgbaPixels.data() +
                        static_cast<std::size_t>(y) * outFrame->strideBytes,
                    surface.constScanLine(y),
                    outFrame->strideBytes);
    }

    {
        std::scoped_lock lock(mutex_);
        const std::size_t bytes = outFrame->byteSize();
        if (bytes <= maxBytes_) {
            if (const auto existing = cache_.find(key); existing != cache_.end()) {
                usedBytes_ -= std::min(usedBytes_, existing->second.frame->byteSize());
                lruKeys_.erase(existing->second.lruIt);
                cache_.erase(existing);
            }
            evictUntilFitsLocked(bytes);
            lruKeys_.push_front(key);
            cache_.emplace(key, CacheEntry{outFrame, lruKeys_.begin()});
            usedBytes_ += bytes;
        }
    }

    return outFrame;
}

std::shared_ptr<const RgbaImageFrame> TextRasterizer::rasterizePlaceholderSlate(
    const std::string& slotLabel,
    const std::string& slotHint,
    std::uint32_t targetCanvasWidth,
    std::uint32_t targetCanvasHeight) {
    ensureGuiPlatformInitialized();

    const std::uint32_t safeRefW = std::max<std::uint32_t>(64U, targetCanvasWidth);
    const std::uint32_t safeRefH = std::max<std::uint32_t>(64U, targetCanvasHeight);

    // Cap rasterized slate resolution at 640px max edge (~900 KB RGBA8) while matching aspect ratio
    constexpr double kMaxSlateEdge = 640.0;
    const double scale =
        std::min(1.0, kMaxSlateEdge / static_cast<double>(std::max(safeRefW, safeRefH)));
    const int slateW = std::max(64, (static_cast<int>(std::llround(safeRefW * scale)) + 1) & ~1);
    const int slateH = std::max(64, (static_cast<int>(std::llround(safeRefH * scale)) + 1) & ~1);

    const std::string key = "__placeholder_slate__|" + slotLabel + "|" + slotHint + "|" +
                            std::to_string(slateW) + "x" + std::to_string(slateH);

    {
        std::scoped_lock lock(mutex_);
        if (const auto it = cache_.find(key); it != cache_.end()) {
            ++hits_;
            lruKeys_.splice(lruKeys_.begin(), lruKeys_, it->second.lruIt);
            return it->second.frame;
        }
        ++misses_;
    }

    QImage surface(slateW, slateH, QImage::Format_RGBA8888_Premultiplied);
    surface.fill(QColor(23, 31, 48, 255)); // Deep studio slate (#171F30)

    QPainter painter(&surface);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    const double minDim = static_cast<double>(std::min(slateW, slateH));
    const double pad = std::max(10.0, minDim * 0.06);
    const QRectF cardRect(pad, pad, slateW - 2.0 * pad, slateH - 2.0 * pad);

    // Subtle inner slate panel + dashed accent border
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(32, 43, 66, 255)); // #202B42
    painter.drawRoundedRect(cardRect, 14.0, 14.0);

    QPen borderPen(QColor(96, 165, 250, 230)); // #60A5FA
    borderPen.setWidthF(std::max(2.0, minDim * 0.008));
    borderPen.setStyle(Qt::DashLine);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(borderPen);
    painter.drawRoundedRect(cardRect.adjusted(4.0, 4.0, -4.0, -4.0), 11.0, 11.0);

    // Center "+" badge circle
    const double cx = slateW * 0.5;
    const double cy = slateH * 0.40;
    const double r = std::max(14.0, minDim * 0.085);
    painter.setPen(QPen(QColor(147, 197, 253, 240), std::max(2.0, r * 0.12)));
    painter.setBrush(QColor(37, 99, 235, 95));
    painter.drawEllipse(QPointF(cx, cy), r, r);
    painter.drawLine(QPointF(cx - r * 0.45, cy), QPointF(cx + r * 0.45, cy));
    painter.drawLine(QPointF(cx, cy - r * 0.45), QPointF(cx, cy + r * 0.45));

    // Slot Label
    const QString qTitle =
        slotLabel.empty() ? QStringLiteral("Media Slot") : QString::fromUtf8(slotLabel.c_str());
    QFont titleFont(QStringLiteral("Segoe UI"));
    titleFont.setBold(true);
    titleFont.setPixelSize(std::max(12, static_cast<int>(std::llround(minDim * 0.070))));
    painter.setFont(titleFont);
    painter.setPen(QColor(243, 244, 246, 255));
    painter.drawText(
        QRectF(cardRect.left() + 12.0, cy + r + 8.0, cardRect.width() - 24.0, minDim * 0.12),
        Qt::AlignHCenter | Qt::AlignVCenter,
        qTitle);

    // "Drop Media Here" subtitle
    QString qSub = QStringLiteral("Drop Media Here");
    if (!slotHint.empty()) {
        qSub += QStringLiteral("  •  ") + QString::fromUtf8(slotHint.c_str());
    }
    QFont subFont(QStringLiteral("Segoe UI"));
    subFont.setPixelSize(std::max(10, static_cast<int>(std::llround(minDim * 0.048))));
    painter.setFont(subFont);
    painter.setPen(QColor(147, 197, 253, 235));
    painter.drawText(
        QRectF(cardRect.left() + 12.0,
               cy + r + 10.0 + minDim * 0.11,
               cardRect.width() - 24.0,
               minDim * 0.10),
        Qt::AlignHCenter | Qt::AlignVCenter,
        qSub);

    painter.end();

    auto outFrame = std::make_shared<RgbaImageFrame>();
    outFrame->width = static_cast<std::uint32_t>(slateW);
    outFrame->height = static_cast<std::uint32_t>(slateH);
    outFrame->strideBytes = static_cast<std::uint32_t>(slateW) * 4U;
    outFrame->referenceCanvasWidth = static_cast<float>(safeRefW);
    outFrame->referenceCanvasHeight = static_cast<float>(safeRefH);
    outFrame->premulRgbaPixels.resize(
        static_cast<std::size_t>(outFrame->strideBytes) * outFrame->height);

    for (int y = 0; y < slateH; ++y) {
        std::memcpy(outFrame->premulRgbaPixels.data() +
                        static_cast<std::size_t>(y) * outFrame->strideBytes,
                    surface.constScanLine(y),
                    outFrame->strideBytes);
    }

    {
        std::scoped_lock lock(mutex_);
        const std::size_t bytes = outFrame->byteSize();
        if (bytes <= maxBytes_) {
            if (const auto existing = cache_.find(key); existing != cache_.end()) {
                usedBytes_ -= std::min(usedBytes_, existing->second.frame->byteSize());
                lruKeys_.erase(existing->second.lruIt);
                cache_.erase(existing);
            }
            evictUntilFitsLocked(bytes);
            lruKeys_.push_front(key);
            cache_.emplace(key, CacheEntry{outFrame, lruKeys_.begin()});
            usedBytes_ += bytes;
        }
    }

    return outFrame;
}

core::Vec2 TextRasterizer::measureNormalizedSize(const core::TextClipSource& source,
                                                 std::uint32_t sequenceWidth,
                                                 std::uint32_t sequenceHeight) {
    const std::uint32_t safeW = std::max<std::uint32_t>(16U, sequenceWidth);
    const std::uint32_t safeH = std::max<std::uint32_t>(16U, sequenceHeight);
    // Rasterize/hit-cache at quarter reference scale (~480x270) if full-res isn't cached yet
    const auto [probeW, probeH] = computePreviewTargetSize(safeW, safeH, PreviewScale::Half);
    auto frame = rasterize(source, 1.0f, probeW, probeH);
    if (!frame || frame->width == 0 || frame->height == 0) {
        return core::Vec2{0.25f, 0.10f};
    }
    return core::Vec2{
        static_cast<float>(frame->width) / static_cast<float>(probeW),
        static_cast<float>(frame->height) / static_cast<float>(probeH),
    };
}

TextRasterizer& sharedTextRasterizer() {
    static TextRasterizer sInstance(32ULL * 1024ULL * 1024ULL);
    return sInstance;
}

} // namespace cutpro::render
