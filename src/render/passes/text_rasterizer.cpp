#include <cutpro/render/passes/text_rasterizer.h>

#include <cutpro/core/model/caption_text.h>

#include <cutpro/core/math/text_unit_animation.h>
#include <cutpro/render/passes/font_registry.h>
#include <cutpro/render/rhi/rhi_context.h>

#include <QtCore/QPointF>
#include <QtCore/QRectF>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTextBoundaryFinder>
#include <QtCore/QtMath>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QFontMetricsF>
#include <QtGui/QGlyphRun>
#include <QtGui/QImage>
#include <QtGui/QLinearGradient>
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

// Only the first `count` words can be active.
[[nodiscard]] int findActiveCaptionWordIndex(const std::vector<core::TimedWord>& words,
                                             std::size_t count,
                                             const core::RationalTime& localTime) noexcept {
    if (count == 0 || !localTime.isValid()) {
        return -1;
    }
    const double tSec = std::max(0.0, localTime.toSecondsDouble());
    for (std::size_t i = 0; i < count; ++i) {
        const double wStart = words[i].startOffset.toSecondsDouble();
        const double wEnd = wStart + std::max(0.001, words[i].duration.toSecondsDouble());
        if (tSec >= wStart - 1e-4 && tSec < wEnd) {
            return static_cast<int>(i);
        }
    }
    // Bridge tiny natural micro-gaps (< 150ms) between adjacent spoken words smoothly
    for (std::size_t i = 0; i < count; ++i) {
        const double wStart = words[i].startOffset.toSecondsDouble();
        const double wEnd = wStart + std::max(0.001, words[i].duration.toSecondsDouble());
        const double nextStart = (i + 1 < count)
                                     ? words[i + 1].startOffset.toSecondsDouble()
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

// Words with a color of their own: the one being spoken and the keywords.
struct ColoredWord {
    ParagraphWordSpan span;
    QColor color;
};

[[nodiscard]] ParagraphWordSpan locateWordSpanInParagraphs(
    const QStringList& paragraphs,
    int targetWordIndex) {
    if (targetWordIndex < 0) {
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

[[nodiscard]] std::size_t countWords(const QString& text) {
    std::size_t count = 0;
    bool inWord = false;
    for (const QChar ch : text) {
        const bool space = ch.isSpace();
        count += (!space && !inWord) ? 1U : 0U;
        inWord = !space;
    }
    return count;
}

[[nodiscard]] QFont makeFont(const core::CaptionStyle& st,
                             float sizeScale,
                             bool bold,
                             float letterSpacing,
                             float scaleK) {
    const QString family = QString::fromUtf8(st.fontFamily.empty() ? "Segoe UI" : st.fontFamily.c_str());
    QFont font;
    // Qt caches font lookups per thread, so a render thread that asked for a family before its file
    // was imported would keep the fallback forever. Repeating the name changes that cache key.
    font.setFamilies(QStringList(1 + FontRegistry::generation() % 16, family));
    const float px = std::clamp(st.fontSize * sizeScale * scaleK, 6.0f, 600.0f);
    font.setPixelSize(std::max(6, static_cast<int>(std::lround(px))));
    font.setBold(bold);
    font.setItalic(st.italic);
    if (std::abs(letterSpacing) > 1e-3f) {
        font.setLetterSpacing(QFont::AbsoluteSpacing, static_cast<qreal>(letterSpacing * scaleK));
    }
    return font;
}

// Block-space rectangle of a character range, limited to the line where the range starts.
[[nodiscard]] QRectF textRangeRect(const QTextLayout& layout, int start, int length) {
    const QTextLine line = layout.lineForTextPosition(start);
    if (!line.isValid()) {
        return {};
    }
    const int end = std::min(start + length, line.textStart() + line.textLength());
    const qreal x0 = line.cursorToX(start);
    const qreal x1 = line.cursorToX(end);
    return QRectF(std::min(x0, x1),
                  line.y(),
                  std::max<qreal>(4.0, std::abs(x1 - x0)),
                  line.height());
}

struct TextPiece {
    std::size_t paragraph = 0;
    std::size_t unit = 0;
    QColor ownColor; // Invalid: the color of its line
    QRectF rect;        // Block space
    QPointF unitCenter; // Pivot shared by all pieces of the unit
    QList<QGlyphRun> runs;
    QPainterPath path; // Empty for bitmap glyphs (color emoji) or when no path was requested
};

[[nodiscard]] std::vector<TextPiece> buildTextPieces(
    const QStringList& paragraphs,
    const std::vector<std::unique_ptr<QTextLayout>>& layouts,
    const std::vector<ColoredWord>& coloredWords,
    std::optional<core::TextAnimationUnit> splitBy,
    bool withPaths) {
    std::vector<TextPiece> out;
    std::size_t nextUnit = 0;

    const auto addPiece = [&](std::size_t p, int start, int end, QColor ownColor, QPointF center) {
        if (end <= start) {
            return;
        }
        TextPiece piece;
        piece.paragraph = p;
        piece.unit = nextUnit;
        piece.ownColor = ownColor;
        piece.rect = textRangeRect(*layouts[p], start, end - start);
        piece.unitCenter = center;
        piece.runs = layouts[p]->glyphRuns(start, end - start);
        if (withPaths) {
            piece.path.setFillRule(Qt::WindingFill);
            for (const QGlyphRun& run : piece.runs) {
                const QRawFont rawFont = run.rawFont();
                const QList<quint32> indices = run.glyphIndexes();
                const QList<QPointF> positions = run.positions();
                const qsizetype n = std::min(indices.size(), positions.size());
                for (qsizetype i = 0; i < n; ++i) {
                    piece.path.addPath(rawFont.pathForGlyph(indices[i]).translated(positions[i]));
                }
            }
        }
        out.push_back(std::move(piece));
    };
    const auto addUnit = [&](std::size_t p, int start, int end) {
        const QPointF center = textRangeRect(*layouts[p], start, end - start).center();
        int pos = start;
        for (const ColoredWord& word : coloredWords) { // In reading order
            if (word.span.paragraphIndex != static_cast<int>(p)) {
                continue;
            }
            const int from = std::clamp(static_cast<int>(word.span.utf16Start), pos, end);
            const int to =
                std::clamp(static_cast<int>(word.span.utf16Start + word.span.utf16Length), pos, end);
            addPiece(p, pos, from, QColor(), center);
            addPiece(p, from, to, word.color, center);
            pos = to;
        }
        addPiece(p, pos, end, QColor(), center);
        ++nextUnit;
    };

    for (std::size_t p = 0; p < layouts.size(); ++p) {
        const QString& text = paragraphs[static_cast<qsizetype>(p)];
        const int size = static_cast<int>(text.size());
        if (size == 0) {
            continue;
        }
        if (!splitBy.has_value()) {
            addUnit(p, 0, size);
        } else if (*splitBy == core::TextAnimationUnit::Line) {
            for (int i = 0; i < layouts[p]->lineCount(); ++i) {
                const QTextLine line = layouts[p]->lineAt(i);
                addUnit(p, line.textStart(), line.textStart() + line.textLength());
            }
        } else if (*splitBy == core::TextAnimationUnit::Word) {
            int pos = 0;
            while (pos < size) {
                while (pos < size && text[pos].isSpace()) ++pos;
                const int start = pos;
                while (pos < size && !text[pos].isSpace()) ++pos;
                if (pos > start) {
                    addUnit(p, start, pos);
                }
            }
        } else {
            QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
            int start = 0;
            while (finder.toNextBoundary() != -1) {
                const int end = static_cast<int>(finder.position());
                if (end > start && !text[start].isSpace()) {
                    addUnit(p, start, end);
                }
                start = end;
            }
        }
    }
    return out;
}

// `dst = max(dst, src shifted by (dx, dy))` on `Alpha8` images of equal size.
void maxShiftedMask(const QImage& src, int dx, int dy, QImage& dst) {
    const int w = src.width();
    const int h = src.height();
    const int x0 = std::max(0, dx);
    const int x1 = std::min(w, w + dx);
    for (int y = std::max(0, dy); y < std::min(h, h + dy); ++y) {
        const std::uint8_t* s = src.constScanLine(y - dy);
        std::uint8_t* d = dst.scanLine(y);
        for (int x = x0; x < x1; ++x) {
            d[x] = std::max(d[x], s[x - dx]);
        }
    }
}

// Coverage that the mask loses when it is moved diagonally by `shift` pixels: the top-left edges
// for a positive shift, the bottom-right edges for a negative one.
[[nodiscard]] QImage edgeMask(const QImage& mask, int shift) {
    QImage out(mask.size(), QImage::Format_Alpha8);
    out.fill(0);
    const int w = mask.width();
    const int h = mask.height();
    for (int y = 0; y < h; ++y) {
        const std::uint8_t* s = mask.constScanLine(y);
        const int sy = y - shift;
        const std::uint8_t* moved = (sy >= 0 && sy < h) ? mask.constScanLine(sy) : nullptr;
        std::uint8_t* d = out.scanLine(y);
        for (int x = 0; x < w; ++x) {
            const int sx = x - shift;
            const int covered = (moved != nullptr && sx >= 0 && sx < w) ? moved[sx] : 0;
            d[x] = static_cast<std::uint8_t>(std::max(0, s[x] - covered));
        }
    }
    return out;
}

[[nodiscard]] QImage tintMask(const QImage& mask, const QColor& color) {
    QImage tinted(mask.size(), QImage::Format_RGBA8888_Premultiplied);
    tinted.fill(color);
    QPainter p(&tinted);
    p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    p.drawImage(0, 0, mask);
    return tinted;
}

// `motionMs` is the clip-local time while letters / words / lines are moving, -1 at rest.
[[nodiscard]] std::string buildCacheKey(const core::CaptionStyle& st,
                                        const QString& visibleText,
                                        int activeWordIdx,
                                        std::size_t translationParagraph,
                                        const std::vector<int>& keywords,
                                        std::int64_t motionMs,
                                        std::int64_t clipMs,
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
        << st.wordHighlightPillColor.b << ',' << st.wordHighlightPillColor.a << '|';
    const auto color = [&oss](const core::ColorRGBA& c) {
        oss << c.r << ',' << c.g << ',' << c.b << ',' << c.a << ':';
    };
    if (st.backgroundColor.a > 0.0f) {
        color(st.backgroundColor);
    }
    if (st.outline.enabled) {
        oss << "|ol:" << st.outline.width << ':';
        color(st.outline.color);
    }
    if (st.gradient.enabled) {
        oss << "|gr:" << st.gradient.angleDegrees << ':';
        color(st.gradient.endColor);
    }
    if (st.extrusion.enabled) {
        oss << "|ex:" << st.extrusion.depth << ':' << st.extrusion.angleDegrees << ':'
            << st.extrusion.bevel << ':';
        color(st.extrusion.color);
    }
    if (st.secondaryLine.enabled) {
        oss << "|sl:" << st.secondaryLine.sizeScale << ':' << st.secondaryLine.bold << ':'
            << st.secondaryLine.letterSpacing << ':';
        color(st.secondaryLine.color);
    }
    if (translationParagraph != core::ComposedCaption::kNone) {
        oss << "|tl:" << translationParagraph << ':' << st.translationLine.enabled << ':'
            << st.translationLine.sizeScale << ':' << st.translationLine.bold << ':'
            << st.translationLine.letterSpacing << ':';
        color(st.translationLine.color);
    }
    if (!keywords.empty()) {
        oss << "|kw:" << st.keyword.sizeScale << ':';
        color(st.keyword.color);
        for (const int word : keywords) {
            oss << word << ',';
        }
    }
    if (st.accent.type != core::TextAccentType::None) {
        oss << "|ac:" << static_cast<int>(st.accent.type) << ':' << st.accent.thickness << ':'
            << st.accent.gap << ':';
        color(st.accent.color);
    }
    if (motionMs >= 0) {
        const core::TextUnitAnimation& a = st.unitAnimation;
        oss << "|ua:" << static_cast<int>(a.type) << ':' << static_cast<int>(a.unit) << ':'
            << a.duration.toSecondsDouble() << ':' << a.intensity << ':' << a.animateOut << ':'
            << a.showCursor << ':' << motionMs << '/' << clipMs;
    }
    oss << "|t:" << visibleText.toUtf8().toStdString();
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
    std::optional<core::RationalTime> clipLocalTime,
    std::optional<core::RationalTime> clipDuration) {
    if (source.text.empty() || targetCanvasWidth < 2 || targetCanvasHeight < 2) {
        return nullptr;
    }

    ensureGuiPlatformInitialized();

    // A translated caption shows other lines and words than `source.text`
    std::optional<core::ComposedCaption> composed;
    if (core::showsTranslation(source)) {
        composed = core::composeCaption(source);
    }
    const std::string& shownText = composed.has_value() ? composed->text : source.text;
    const std::size_t translationParagraph =
        composed.has_value() ? composed->translationParagraph : core::ComposedCaption::kNone;

    const QString fullText =
        QString::fromUtf8(shownText.data(), static_cast<qsizetype>(shownText.size()));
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
        source.captionData.has_value() && clipLocalTime.has_value();
    const std::vector<core::TimedWord>* spokenWords =
        composed.has_value() ? &composed->words
                             : (source.captionData.has_value() ? &source.captionData->words : nullptr);
    const std::size_t highlightable =
        composed.has_value() ? composed->spokenWords : (spokenWords != nullptr ? spokenWords->size() : 0);

    int activeWordIdx = highlightRequested
                            ? findActiveCaptionWordIndex(*spokenWords, highlightable, *clipLocalTime)
                            : -1;
    if (activeWordIdx < 0 && clipLocalTime.has_value() &&
        st.unitAnimation.type == core::TextUnitAnimationType::Highlight) {
        activeWordIdx = core::TextUnitAnimationEvaluator::highlightedWord(
            st.unitAnimation, countWords(visibleText), *clipLocalTime);
    }

    std::vector<int> keywords; // Word indices
    if (st.keyword.enabled && spokenWords != nullptr) {
        for (std::size_t i = 0; i < highlightable; ++i) {
            if ((*spokenWords)[i].emphasized) {
                keywords.push_back(static_cast<int>(i));
            }
        }
    }
    const bool unitsMoving = clipLocalTime.has_value() && clipDuration.has_value() &&
                             core::TextUnitAnimationEvaluator::isMoving(
                                 st.unitAnimation, *clipLocalTime, *clipDuration, spokenWords);
    const auto toMs = [](const core::RationalTime& t) {
        return static_cast<std::int64_t>(std::llround(t.toSecondsDouble() * 1000.0));
    };
    const std::string key = buildCacheKey(st,
                                          visibleText,
                                          activeWordIdx,
                                          translationParagraph,
                                          keywords,
                                          unitsMoving ? toMs(*clipLocalTime) : -1,
                                          unitsMoving ? toMs(*clipDuration) : 0,
                                          targetCanvasWidth,
                                          targetCanvasHeight);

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
    const double maxWrapWidth = std::max(32.0, static_cast<double>(targetCanvasWidth) * 0.88);
    const QFont font = makeFont(st, 1.0f, st.bold, st.letterSpacing, scaleK);
    // Look of a line that differs from the first one, or null
    const auto lineStyle = [&](std::size_t paragraph) -> const core::TextSecondaryLineStyle* {
        if (paragraph >= translationParagraph) {
            return st.translationLine.enabled ? &st.translationLine : nullptr;
        }
        return st.secondaryLine.enabled && paragraph > 0 ? &st.secondaryLine : nullptr;
    };
    const auto fontFor = [&](std::size_t paragraph, float extraScale = 1.0f) {
        const core::TextSecondaryLineStyle* line = lineStyle(paragraph);
        return line != nullptr
                   ? makeFont(st, line->sizeScale * extraScale, line->bold, line->letterSpacing, scaleK)
                   : (extraScale == 1.0f ? font : makeFont(st, extraScale, st.bold, st.letterSpacing, scaleK));
    };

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

    const double lineHeightFactor = std::clamp(static_cast<double>(st.lineHeight), 0.75, 3.0);

    const QStringList paragraphs = visibleText.split(QLatin1Char('\n'));
    const ParagraphWordSpan activeSpan = locateWordSpanInParagraphs(paragraphs, activeWordIdx);

    // The spoken word keeps the highlight color even when it is a keyword
    std::vector<ColoredWord> coloredWords;
    if (activeSpan.utf16Length > 0) {
        coloredWords.push_back({activeSpan, toQColor(st.highlightColor)});
    }
    std::vector<QList<QTextLayout::FormatRange>> formats(static_cast<std::size_t>(paragraphs.size()));
    for (const int word : keywords) {
        const ParagraphWordSpan span = locateWordSpanInParagraphs(paragraphs, word);
        if (span.utf16Length <= 0) {
            continue; // Not typed in yet
        }
        if (word != activeWordIdx) {
            coloredWords.push_back({span, toQColor(st.keyword.color)});
        }
        if (st.keyword.sizeScale > 1.001f) {
            QTextLayout::FormatRange larger;
            larger.start = static_cast<int>(span.utf16Start);
            larger.length = static_cast<int>(span.utf16Length);
            larger.format.setFont(fontFor(static_cast<std::size_t>(span.paragraphIndex), st.keyword.sizeScale));
            formats[static_cast<std::size_t>(span.paragraphIndex)].push_back(larger);
        }
    }
    std::sort(coloredWords.begin(), coloredWords.end(), [](const ColoredWord& a, const ColoredWord& b) {
        return std::pair(a.span.paragraphIndex, a.span.utf16Start) <
               std::pair(b.span.paragraphIndex, b.span.utf16Start);
    });
    for (const ColoredWord& word : coloredWords) {
        QTextLayout::FormatRange range;
        range.start = static_cast<int>(word.span.utf16Start);
        range.length = static_cast<int>(word.span.utf16Length);
        range.format.setForeground(word.color);
        formats[static_cast<std::size_t>(word.span.paragraphIndex)].push_back(range);
    }

    std::vector<std::unique_ptr<QTextLayout>> layouts;
    layouts.reserve(static_cast<std::size_t>(paragraphs.size()));

    // First pass: measure natural unwrapped/wrapped text block width & height
    double maxNaturalLineWidth = 0.0;
    for (const QString& para : paragraphs) {
        auto layout = std::make_unique<QTextLayout>(para.isEmpty() ? QStringLiteral(" ") : para,
                                                    fontFor(layouts.size()));
        layout->setTextOption(textOpt);
        layout->setFormats(formats[layouts.size()]);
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
        auto layout = std::make_unique<QTextLayout>(para, fontFor(pIdx));
        layout->setTextOption(textOpt);
        const double lineAdvance =
            std::max(4.0, QFontMetricsF(fontFor(pIdx)).height() * lineHeightFactor);

        layout->setFormats(formats[pIdx]);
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
    const float outlinePx =
        st.outline.enabled ? std::clamp(st.outline.width, 0.0f, core::TextOutlineStyle::kMaxWidth) * scaleK
                           : 0.0f;
    const float contourPx = strokePx + outlinePx;
    const bool hasBox = st.backgroundBox.enabled || (st.backgroundColor.a > 0.01f);
    const float boxPadX = hasBox ? std::max(4.0f, st.backgroundBox.paddingX * scaleK) : 0.0f;
    const float boxPadY = hasBox ? std::max(4.0f, st.backgroundBox.paddingY * scaleK) : 0.0f;
    const float boxRadius = hasBox ? std::max(0.0f, st.backgroundBox.cornerRadius * scaleK) : 0.0f;

    const float shadowBlurPx =
        st.shadow.enabled ? std::clamp(st.shadow.blurRadius * scaleK, 0.0f, 32.0f) : 0.0f;
    const float shadowOffX = st.shadow.enabled ? (st.shadow.offsetX * scaleK) : 0.0f;
    const float shadowOffY = st.shadow.enabled ? (st.shadow.offsetY * scaleK) : 0.0f;

    const float depthPx =
        st.extrusion.enabled
            ? std::clamp(st.extrusion.depth, 0.0f, core::TextExtrusionStyle::kMaxDepth) * scaleK
            : 0.0f;
    const double depthAngle = qDegreesToRadians(static_cast<double>(st.extrusion.angleDegrees));
    const QPointF depthVec(depthPx * std::cos(depthAngle), depthPx * std::sin(depthAngle));

    const bool hasWordPill =
        (activeSpan.paragraphIndex >= 0 && activeSpan.utf16Length > 0 &&
         st.wordHighlightPillEnabled && st.wordHighlightPillColor.a > 0.01f);
    const float wordPillPadX = hasWordPill ? std::max(3.0f, 8.0f * scaleK) : 0.0f;
    const float wordPillPadY = hasWordPill ? std::max(2.0f, 4.0f * scaleK) : 0.0f;
    const float wordPillRadius = hasWordPill ? std::max(2.0f, 8.0f * scaleK) : 0.0f;

    const bool hasAccent = st.accent.type != core::TextAccentType::None &&
                           st.accent.thickness > 0.0f && st.accent.color.a > 0.005f;
    const float accentPx =
        hasAccent ? std::max(1.0f,
                             std::clamp(st.accent.thickness, 0.0f, core::TextAccentStyle::kMaxThickness) *
                                 scaleK)
                  : 0.0f;
    const float accentReach =
        hasAccent ? accentPx + std::clamp(st.accent.gap, 0.0f, core::TextAccentStyle::kMaxGap) * scaleK
                  : 0.0f;
    const auto accentPad = [&](core::TextAccentType side) {
        return st.accent.type == side || st.accent.type == core::TextAccentType::Frame ? accentReach
                                                                                       : 0.0f;
    };

    // Same on all four sides, so the settled text sits exactly where the moving text ends up
    const double motionPad = unitsMoving ? QFontMetricsF(font).height() * 1.3 : 0.0;
    const auto sidePad = [&](float box, float pill, float shadowOffset, double depth, float accent) {
        const double ink = contourPx + std::max(shadowBlurPx + std::max(0.0f, shadowOffset),
                                                static_cast<float>(std::abs(depth)));
        return std::ceil(std::max({static_cast<double>(box + accent), static_cast<double>(pill), ink}) +
                         motionPad + 4.0);
    };
    const double padLeft = sidePad(boxPadX,
                                   wordPillPadX,
                                   -shadowOffX,
                                   depthVec.x(),
                                   accentPad(core::TextAccentType::LeftBar));
    const double padRight = sidePad(boxPadX,
                                    wordPillPadX,
                                    shadowOffX,
                                    depthVec.x(),
                                    st.accent.type == core::TextAccentType::Frame ? accentReach : 0.0f);
    const double padTop = sidePad(boxPadY,
                                  wordPillPadY,
                                  -shadowOffY,
                                  depthVec.y(),
                                  accentPad(core::TextAccentType::Overline));
    const double padBottom = sidePad(boxPadY,
                                     wordPillPadY,
                                     shadowOffY,
                                     depthVec.y(),
                                     accentPad(core::TextAccentType::Underline));

    const int imgW = std::clamp(
        static_cast<int>(std::ceil(blockWidth + padLeft + padRight)), 4, 4096);
    const int imgH = std::clamp(
        static_cast<int>(std::ceil(textBlockH + padTop + padBottom)), 4, 4096);

    QImage surface(imgW, imgH, QImage::Format_RGBA8888_Premultiplied);
    surface.fill(Qt::transparent);

    const QPointF textOrigin(padLeft, padTop);

    // The text cut into independently posed pieces: one per letter / word / line while the unit
    // animation runs, otherwise one per paragraph. The highlighted word is always its own piece.
    const bool gradientFill = st.gradient.enabled;
    const bool needGlyphPath = contourPx > 0.05f || gradientFill;
    const std::vector<TextPiece> pieces = buildTextPieces(
        paragraphs,
        layouts,
        coloredWords,
        unitsMoving ? std::optional<core::TextAnimationUnit>(st.unitAnimation.unit) : std::nullopt,
        needGlyphPath);
    std::vector<core::EvaluatedTextUnit> poses;
    if (unitsMoving) {
        const std::size_t unitCount = pieces.empty() ? 0 : pieces.back().unit + 1;
        poses.reserve(unitCount);
        for (std::size_t i = 0; i < unitCount; ++i) {
            poses.push_back(core::TextUnitAnimationEvaluator::evaluateUnit(
                st.unitAnimation, i, unitCount, *clipLocalTime, *clipDuration, spokenWords));
        }
    }
    const double emPx = QFontMetricsF(font).height();

    // Runs `draw(piece)` with the painter moved to the text block and to the piece's pose
    const auto forEachPiece = [&](QPainter& p, const auto& draw) {
        for (const TextPiece& piece : pieces) {
            p.save();
            p.translate(textOrigin);
            if (unitsMoving) {
                const core::EvaluatedTextUnit& pose = poses[piece.unit];
                if (pose.opacity <= 0.002f) {
                    p.restore();
                    continue;
                }
                p.setOpacity(pose.opacity);
                const QPointF c = piece.unitCenter;
                p.translate(c + QPointF(pose.offsetXEm * emPx, pose.offsetYEm * emPx));
                p.rotate(pose.rotationDegrees);
                p.scale(pose.scale, pose.scale);
                p.translate(-c);
            }
            draw(piece);
            p.restore();
        }
    };
    const auto strokePieces = [&](QPainter& p, const QColor& color, float widthPx) {
        const QPen pen(color, widthPx * 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        forEachPiece(p, [&](const TextPiece& piece) {
            if (!piece.path.isEmpty()) {
                p.strokePath(piece.path, pen);
            }
        });
    };
    const auto drawRuns = [](QPainter& p, const TextPiece& piece) {
        for (const QGlyphRun& run : piece.runs) {
            p.drawGlyphRun(QPointF(0.0, 0.0), run);
        }
    };
    // Coverage of the text, optionally including its stroke and outline
    const auto renderMask = [&](const QPointF& offset, bool withContour) {
        QImage mask(imgW, imgH, QImage::Format_Alpha8);
        mask.fill(0);
        QPainter mp(&mask);
        mp.setRenderHint(QPainter::Antialiasing, true);
        mp.setRenderHint(QPainter::TextAntialiasing, true);
        mp.translate(offset);
        if (withContour && contourPx > 0.05f) {
            strokePieces(mp, Qt::white, contourPx);
        }
        forEachPiece(mp, [&](const TextPiece& piece) {
            mp.setPen(Qt::white);
            drawRuns(mp, piece);
        });
        return mask;
    };

    QPainter painter(&surface);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    // 1. Rounded Background Box
    const QRectF contentRect(padLeft - boxPadX,
                             padTop - boxPadY,
                             blockWidth + 2.0 * boxPadX,
                             textBlockH + 2.0 * boxPadY);
    if (hasBox) {
        const core::ColorRGBA boxCol =
            st.backgroundBox.enabled ? st.backgroundBox.color : st.backgroundColor;
        painter.setPen(Qt::NoPen);
        painter.setBrush(toQColor(boxCol));
        painter.drawRoundedRect(contentRect, boxRadius, boxRadius);
    }

    // 1a. Accent bar / line / frame
    if (hasAccent) {
        const double reach = accentReach;
        QRectF bar = contentRect;
        switch (st.accent.type) {
            case core::TextAccentType::LeftBar:
                bar = QRectF(contentRect.left() - reach, contentRect.top(), accentPx, contentRect.height());
                break;
            case core::TextAccentType::Underline:
                bar = QRectF(contentRect.left(), contentRect.bottom() + reach - accentPx, contentRect.width(), accentPx);
                break;
            case core::TextAccentType::Overline:
                bar = QRectF(contentRect.left(), contentRect.top() - reach, contentRect.width(), accentPx);
                break;
            case core::TextAccentType::Frame:
            case core::TextAccentType::None:
                break;
        }
        const QColor accentColor = toQColor(st.accent.color);
        if (st.accent.type == core::TextAccentType::Frame) {
            const double inset = reach - accentPx * 0.5;
            painter.setPen(QPen(accentColor, accentPx, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(contentRect.adjusted(-inset, -inset, inset, inset));
        } else {
            painter.fillRect(bar, accentColor);
        }
    }

    // 1b. CapCut-Style Active Word Highlight Pill (using HarfBuzz-shaped `QTextLine::cursorToX`)
    if (hasWordPill &&
        static_cast<std::size_t>(activeSpan.paragraphIndex) < layouts.size()) {
        const QRectF wordRect = textRangeRect(*layouts[static_cast<std::size_t>(activeSpan.paragraphIndex)],
                                              static_cast<int>(activeSpan.utf16Start),
                                              static_cast<int>(activeSpan.utf16Length));
        if (!wordRect.isNull()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(toQColor(st.wordHighlightPillColor));
            painter.drawRoundedRect(
                wordRect.translated(textOrigin)
                    .adjusted(-wordPillPadX, -wordPillPadY, wordPillPadX, wordPillPadY),
                wordPillRadius,
                wordPillRadius);
        }
    }

    // 2. Soft Drop Shadow (blurred Alpha8 mask tinted with `st.shadow.color`)
    if (st.shadow.enabled && st.shadow.color.a > 0.005f) {
        QImage shadowAlpha = renderMask(QPointF(shadowOffX, shadowOffY), /*withContour=*/true);
        const int blurRad = static_cast<int>(std::lround(shadowBlurPx));
        if (blurRad > 0) {
            blurAlpha8InPlace(shadowAlpha, blurRad);
        }
        painter.drawImage(0, 0, tintMask(shadowAlpha, toQColor(st.shadow.color)));
    }

    // 2b. 3D extrusion: the silhouette swept along `depthVec`, darker the farther it recedes
    if (depthPx >= 0.5f) {
        const QImage silhouette = renderMask(QPointF(0.0, 0.0), /*withContour=*/true);
        const int steps = std::clamp(static_cast<int>(std::ceil(depthPx)), 1, 64);
        constexpr int kShades = 3;
        const QColor side = toQColor(st.extrusion.color);
        for (int shade = kShades - 1; shade >= 0; --shade) { // Farthest first
            QImage swept(imgW, imgH, QImage::Format_Alpha8);
            swept.fill(0);
            const int from = steps * shade / kShades;
            const int to = steps * (shade + 1) / kShades;
            for (int i = from + 1; i <= to; ++i) {
                const double f = static_cast<double>(i) / steps;
                maxShiftedMask(silhouette,
                               static_cast<int>(std::lround(depthVec.x() * f)),
                               static_cast<int>(std::lround(depthVec.y() * f)),
                               swept);
            }
            const double light = 1.0 - 0.22 * shade;
            painter.drawImage(0,
                              0,
                              tintMask(swept,
                                       QColor::fromRgbF(static_cast<float>(side.redF() * light),
                                                        static_cast<float>(side.greenF() * light),
                                                        static_cast<float>(side.blueF() * light),
                                                        side.alphaF())));
        }
    }

    // 3. Vector contours (drawn UNDER glyph fill so they never eat into thin stems or Bangla matras)
    if (outlinePx > 0.05f) {
        strokePieces(painter, toQColor(st.outline.color), contourPx);
    }
    if (strokePx > 0.05f) {
        strokePieces(painter, toQColor(st.strokeColor), strokePx);
    }

    // 4. Crisp Shaped Text Fill (`QTextLayout::draw` preserves color emoji & subpixel antialiasing)
    const auto paragraphColor = [&](std::size_t paragraph) {
        const core::TextSecondaryLineStyle* line = lineStyle(paragraph);
        return toQColor(line != nullptr ? line->color : st.fillColor);
    };
    if (!unitsMoving && !gradientFill) {
        for (std::size_t i = 0; i < layouts.size(); ++i) {
            painter.setPen(paragraphColor(i));
            layouts[i]->draw(&painter, textOrigin);
        }
    } else {
        QBrush gradientBrush;
        if (gradientFill) {
            const double a = qDegreesToRadians(static_cast<double>(st.gradient.angleDegrees));
            const QPointF dir(std::cos(a), std::sin(a));
            const QPointF mid(blockWidth * 0.5, textBlockH * 0.5);
            const double half =
                std::abs(dir.x()) * blockWidth * 0.5 + std::abs(dir.y()) * textBlockH * 0.5;
            QLinearGradient g(mid - dir * half, mid + dir * half);
            g.setColorAt(0.0, toQColor(st.fillColor));
            g.setColorAt(1.0, toQColor(st.gradient.endColor));
            gradientBrush = QBrush(g);
        }
        forEachPiece(painter, [&](const TextPiece& piece) {
            const bool usesGradient =
                gradientFill && !piece.ownColor.isValid() && lineStyle(piece.paragraph) == nullptr;
            if (usesGradient && !piece.path.isEmpty()) {
                painter.fillPath(piece.path, gradientBrush);
                return;
            }
            painter.setPen(piece.ownColor.isValid() ? piece.ownColor : paragraphColor(piece.paragraph));
            drawRuns(painter, piece);
        });
    }

    // 5. Bevel: lit top-left edges and shaded bottom-right edges on the face
    if (depthPx >= 0.5f && st.extrusion.bevel > 0.005f) {
        const QImage face = renderMask(QPointF(0.0, 0.0), /*withContour=*/false);
        const int width = std::max(1, static_cast<int>(std::lround(emPx * 0.022)));
        const float strength = std::clamp(st.extrusion.bevel, 0.0f, 1.0f);
        painter.drawImage(
            0, 0, tintMask(edgeMask(face, width), QColor::fromRgbF(1.0f, 1.0f, 1.0f, 0.75f * strength)));
        painter.drawImage(
            0, 0, tintMask(edgeMask(face, -width), QColor::fromRgbF(0.0f, 0.0f, 0.0f, 0.55f * strength)));
    }

    // 6. Typing cursor after the last visible letter
    if (unitsMoving && st.unitAnimation.showCursor &&
        st.unitAnimation.type == core::TextUnitAnimationType::Typewriter) {
        for (auto it = pieces.rbegin(); it != pieces.rend(); ++it) {
            if (poses[it->unit].opacity > 0.5f) {
                const double w = std::max(1.0, emPx * 0.055);
                painter.fillRect(QRectF(textOrigin.x() + it->rect.right() + w,
                                        textOrigin.y() + it->rect.top() + it->rect.height() * 0.12,
                                        w,
                                        it->rect.height() * 0.76),
                                 paragraphColor(it->paragraph));
                break;
            }
        }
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
