// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "translationlayout.h"

#include "textanalysis.h"

#include <QElapsedTimer>
#include <QFontMetricsF>
#include <QHash>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace translate {

namespace {

qreal linearChannel(int value)
{
    const qreal c = value / 255.0;
    return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

qreal relativeLuminance(const QColor& color)
{
    return 0.2126 * linearChannel(color.red()) +
           0.7152 * linearChannel(color.green()) +
           0.0722 * linearChannel(color.blue());
}

// Tight bounds of the glyph pixels inside `box`, so the patch covers the text
// (plus a 1-3 px margin) instead of an oversized detector rectangle.
QRect findInkRect(const QImage& image, const QRect& box, const QColor& background)
{
    if (box.width() < 3 || box.height() < 3) {
        return box;
    }
    const LabColor bg = rgbToLab(background);
    const int step = box.height() > 80 ? 2 : 1;
    QRect ink;
    int strong = 0;
    for (int y = box.top(); y <= box.bottom(); y += step) {
        const QRgb* row =
          reinterpret_cast<const QRgb*>(image.constScanLine(qBound(0, y, image.height() - 1)));
        for (int x = box.left(); x <= box.right(); x += step) {
            const qreal distance = labDistance(rgbToLab(QColor(row[qBound(0, x, image.width() - 1)])), bg);
            if (distance > 16.0) {
                const QRect pixel(x, y, step, step);
                ink = ink.isNull() ? pixel : ink.united(pixel);
                ++strong;
            }
        }
    }
    if (strong < 4 || ink.width() < box.width() * 0.25 ||
        ink.height() < box.height() * 0.25) {
        return box;
    }
    return ink.intersected(QRect(QPoint(0, 0), image.size()));
}

QStringList fontFamiliesForLanguage(Language language)
{
    switch (language) {
        case Language::Japanese:
            return { QStringLiteral("Yu Gothic UI"),
                     QStringLiteral("Meiryo"),
                     QStringLiteral("Microsoft YaHei UI"),
                     QStringLiteral("Segoe UI") };
        case Language::Chinese:
            return { QStringLiteral("Microsoft YaHei UI"),
                     QStringLiteral("Microsoft YaHei"),
                     QStringLiteral("Segoe UI") };
        default:
            return { QStringLiteral("Segoe UI"),
                     QStringLiteral("Microsoft YaHei UI") };
    }
}

QStringList fontFamiliesFor(const QString& text)
{
    return fontFamiliesForLanguage(detectLanguage(text));
}

bool isCjkGlyph(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF) ||
           (u >= 0x3040 && u <= 0x30FF) || (u >= 0x3000 && u <= 0x303F) ||
           (u >= 0xFF00 && u <= 0xFFEF);
}

bool isPunctOnlyToken(const QString& token)
{
    if (token.isEmpty()) {
        return false;
    }
    for (QChar c : token) {
        if (c.isLetterOrNumber()) {
            return false;
        }
    }
    return true;
}

bool isAsciiWordToken(const QString& token)
{
    return !token.isEmpty() && token.at(0).unicode() < 128 &&
           token.at(0).isLetterOrNumber();
}

bool isCjkToken(const QString& token)
{
    for (QChar c : token) {
        if (isCjkGlyph(c)) {
            return true;
        }
    }
    return false;
}

bool isClosingPunctuation(const QString& token)
{
    if (token.size() != 1) {
        return false;
    }
    static const QString closing =
      QStringLiteral("。，、；：！？）】」』》〉.,;:!?)]}%");
    return closing.contains(token.at(0));
}

// Splits translated text into layout tokens: Latin words stay whole, each CJK
// glyph (and each CJK punctuation mark) is its own token, and runs of ASCII
// punctuation ("...", "?!") stay together.
QStringList tokenizeForLayout(const QString& text)
{
    QStringList tokens;
    const int n = text.size();
    int i = 0;
    while (i < n) {
        const QChar c = text.at(i);
        if (c.isSpace()) {
            ++i;
            continue;
        }
        if (isCjkGlyph(c)) {
            tokens.append(QString(c));
            ++i;
            continue;
        }
        if (!c.isLetterOrNumber()) {
            int j = i + 1;
            while (j < n && !text.at(j).isSpace() && !isCjkGlyph(text.at(j)) &&
                   !text.at(j).isLetterOrNumber()) {
                ++j;
            }
            tokens.append(text.mid(i, j - i));
            i = j;
            continue;
        }
        int j = i + 1;
        while (j < n && !text.at(j).isSpace() && !isCjkGlyph(text.at(j)) &&
               (text.at(j).isLetterOrNumber() || text.at(j) == QLatin1Char('\'') ||
                text.at(j) == QLatin1Char('-') || text.at(j) == QLatin1Char('_'))) {
            ++j;
        }
        tokens.append(text.mid(i, j - i));
        i = j;
    }
    return tokens;
}

QString joinLayoutTokens(const QStringList& tokens,
                         int begin,
                         int end,
                         Language target)
{
    QString out;
    for (int i = begin; i < end; ++i) {
        const QString& token = tokens.at(i);
        if (i > begin) {
            const QString& prev = tokens.at(i - 1);
            bool space = false;
            if (target == Language::English) {
                space = !isCjkToken(prev) && !isCjkToken(token);
                if (isPunctOnlyToken(token)) {
                    space = false; // "Hello" + "," / "world" + "!"
                }
                if (isPunctOnlyToken(prev) && prev.size() == 1 &&
                    QStringLiteral("([{\"'\u201c\u2018").contains(prev.at(0))) {
                    space = false;
                }
            } else {
                // CJK output: characters join directly; only two neighbouring
                // Latin words/numbers keep a space.
                space = isAsciiWordToken(prev) && isAsciiWordToken(token);
            }
            if (isClosingPunctuation(token)) {
                space = false;
            }
            if (space) {
                out += QLatin1Char(' ');
            }
        }
        out += token;
    }
    return out;
}

// Placement of the translated line in `patchTarget` units: exactly the ink
// box's left, top, width and height mapped from image pixels, so the original
// start and end of the line are what the fit has to hit.
QRectF textRectFor(const RenderLine& line,
                   const QRectF& patchTarget,
                   qreal scale)
{
    const QRect ink = line.ink.isNull() ? line.box : line.ink;
    const QRect patch = line.patch.isNull() ? ink.adjusted(-2, -2, 2, 2) : line.patch;
    const qreal sx = patch.width() > 0 ? patchTarget.width() / patch.width() : scale;
    const qreal sy = patch.height() > 0 ? patchTarget.height() / patch.height() : scale;
    return QRectF(patchTarget.x() + (ink.x() - patch.x()) * sx,
                  patchTarget.y() + (ink.y() - patch.y()) * sy,
                  ink.width() * sx,
                  ink.height() * sy);
}

// Alignment of a line inside its block: centred lines sit centred in the block,
// right-aligned lines share the right edge but not the left, everything else is
// left-aligned (the default for both Latin and CJK UI text).
Qt::Alignment alignmentFor(const OcrLine& line, const QRect& blockRect)
{
    const QRect& box = line.box;
    if (blockRect.width() <= box.width() * 1.15) {
        return Qt::AlignLeft;
    }
    const qreal slack = blockRect.width() * 0.08;
    const qreal leftDelta = qAbs(box.left() - blockRect.left());
    const qreal rightDelta = qAbs(box.right() - blockRect.right());
    const qreal centreDelta = qAbs(box.center().x() - blockRect.center().x());
    if (centreDelta <= slack && leftDelta > slack && rightDelta > slack) {
        return Qt::AlignHCenter;
    }
    if (rightDelta <= slack && leftDelta > slack) {
        return Qt::AlignRight;
    }
    return Qt::AlignLeft;
}

// Placement rectangle inside a patch: a hair of padding on each side so text
// does not touch the edge of the repair fill.
QRectF insetForText(const QRectF& patchTarget, qreal scale)
{
    const qreal margin = qMax<qreal>(1.0, 1.5 * scale);
    return patchTarget.adjusted(margin, 0.5 * scale, -margin, -0.5 * scale);
}

} // namespace

FittedText fitTranslationText(const RenderLine& line,
                              const QRectF& patchTarget,
                              qreal scale)
{
    FittedText result;
    const QString text = line.translation.trimmed();
    if (text.isEmpty() || patchTarget.isEmpty()) {
        return result;
    }
    const QRectF rect = textRectFor(line, patchTarget, scale);
    if (rect.width() < 2 || rect.height() < 2) {
        result.bounds = rect;
        return result;
    }
    QFont font;
    font.setFamilies(fontFamiliesFor(text));
    font.setStyleStrategy(QFont::PreferAntialias);
    font.setLetterSpacing(QFont::AbsoluteSpacing, 0.0);
    const qreal basePx = qMax<qreal>(6.0, line.fontSizePx * scale);
    auto naturalWidthAt = [&](int pixel) {
        font.setPixelSize(pixel);
        font.setLetterSpacing(QFont::AbsoluteSpacing, 0.0);
        return QFontMetricsF(font).horizontalAdvance(text);
    };
    // Tracking that makes the line end where the original line ended: solve
    // for the absolute letter spacing, clamped to a readable range.
    auto solveSpacing = [&](int pixel, qreal* spacingOut, qreal* finalOut) {
        const qreal natural = naturalWidthAt(pixel);
        font.setLetterSpacing(QFont::AbsoluteSpacing, 1.0);
        const qreal unit = QFontMetricsF(font).horizontalAdvance(text) - natural;
        qreal spacing = 0.0;
        if (unit > 0.05) {
            spacing = (rect.width() - natural) / unit;
        }
        spacing = qBound(-0.08 * pixel, spacing, 0.42 * pixel);
        font.setLetterSpacing(QFont::AbsoluteSpacing, spacing);
        const qreal finalWidth = QFontMetricsF(font).horizontalAdvance(text);
        *spacingOut = spacing;
        *finalOut = finalWidth;
    };
    // Start at the original font size; only shrink when the translation would
    // run past the original line end.
    int pixel = qMax(4, int(std::lround(basePx)));
    while (naturalWidthAt(pixel) > rect.width() * 1.02 && pixel > 4) {
        const int next = qMax(4, int(std::floor(pixel * 0.95)));
        if (next == pixel) {
            break;
        }
        pixel = next;
    }
    qreal spacing = 0.0;
    qreal finalWidth = 0.0;
    solveSpacing(pixel, &spacing, &finalWidth);
    // If tighter tracking is not enough (hit its limit on a very long or very
    // short line), step the font down until the line really stays in bounds.
    while (finalWidth > rect.width() + 0.5 && pixel > 4) {
        pixel -= 1;
        solveSpacing(pixel, &spacing, &finalWidth);
    }
    // Vertical fit: the glyph ink (Latin descenders, CJK bottom strokes) has to
    // stay inside the original ink box. The old code sized the font from the
    // ink height alone and drew centred inside the box, which let the font's
    // line height overflow and had Qt clip the bottom of the glyphs at the
    // repair patch. Measure the tight glyph box instead and step down until it
    // fits.
    auto tightHeightAt = [&](int px) {
        font.setPixelSize(px);
        font.setLetterSpacing(QFont::AbsoluteSpacing, 0.0);
        return QFontMetricsF(font).tightBoundingRect(text).height();
    };
    while (tightHeightAt(pixel) > rect.height() + 0.5 && pixel > 4) {
        pixel -= 1;
        solveSpacing(pixel, &spacing, &finalWidth);
    }
    font.setPixelSize(pixel);
    font.setLetterSpacing(QFont::AbsoluteSpacing, spacing);
    const QFontMetricsF finalMetrics(font);
    QRectF tight = finalMetrics.tightBoundingRect(text);
    if (tight.width() <= 0.0 || tight.height() <= 0.0) {
        tight = finalMetrics.boundingRect(text);
    }
    // Centre the actual ink vertically in the original line box and put the
    // ink's left edge on the original start x (baseline drawing, no rect clip).
    const qreal baselineY = rect.center().y() - tight.center().y();
    result.pixelSize = pixel;
    result.letterSpacing = spacing;
    result.bounds = QRectF(rect.x(), rect.y(), qMin(finalWidth, rect.width()),
                           rect.height());
    result.glyphs = QRectF(rect.x(), baselineY + tight.top(),
                           qMin(tight.width(), rect.width()), tight.height());
    result.baseline = QPointF(rect.x() - tight.left(), baselineY);
    result.fits = finalWidth <= rect.width() + 1.0 &&
                  tight.height() <= rect.height() + 1.0;
    return result;
}

namespace {

// One translated line: the font size and tracking come from
// fitTranslationText; the glyphs are drawn from the QString at paint time so
// nothing is baked into the model and toggling stays lossless.
void paintLine(QPainter* painter,
               const RenderLine& line,
               const QRectF& patchTarget,
               qreal scale)
{
    if (line.translation.trimmed().isEmpty() || patchTarget.isEmpty()) {
        return;
    }
    const FittedText fitted = fitTranslationText(line, patchTarget, scale);
    if (fitted.pixelSize <= 0 || fitted.bounds.width() <= 0) {
        return;
    }
    QFont font;
    font.setFamilies(fontFamiliesFor(line.translation));
    font.setStyleStrategy(QFont::PreferAntialias);
    font.setPixelSize(qMax(4, fitted.pixelSize));
    font.setLetterSpacing(QFont::AbsoluteSpacing, fitted.letterSpacing);
    painter->save();
    painter->setClipRect(patchTarget, Qt::IntersectClip);
    painter->setFont(font);
    painter->setPen(line.textColor);
    // Draw from the fitted baseline instead of inside the text rect:
    // drawText(QRectF, ...) clips to that rect, which used to cut the lower
    // part of the glyphs (descenders / CJK bottom strokes). The patch clip
    // still bounds the result and the glyph box is already inside it.
    painter->drawText(fitted.baseline, line.translation.trimmed());
    painter->restore();
}

} // namespace

QColor readableTextColor(const QColor& wanted, const QColor& background)
{
    const qreal wantedL = relativeLuminance(wanted);
    const qreal bgL = relativeLuminance(background);
    const qreal contrast = (qMax(wantedL, bgL) + 0.05) / (qMin(wantedL, bgL) + 0.05);
    if (contrast >= 2.8) {
        return wanted;
    }
    // Pick black or white by whichever contrasts more with the background.
    const qreal whiteContrast = (1.0 + 0.05) / (bgL + 0.05);
    const qreal blackContrast = (bgL + 0.05) / 0.05;
    return whiteContrast > blackContrast ? QColor(Qt::white) : QColor(Qt::black);
}

RenderModel buildRenderModel(const QImage& original,
                             const OcrResult& ocr,
                             const QHash<int, QString>& translations)
{
    QElapsedTimer clock;
    clock.start();
    RenderModel model;
    if (original.isNull()) {
        return model;
    }
    model.original = original.format() == QImage::Format_RGB32
                       ? original
                       : original.convertToFormat(QImage::Format_RGB32);
    model.imageSize = model.original.size();

    // Block rectangles for alignment estimation.
    QHash<int, QRect> blockRects;
    for (const OcrLine& line : ocr.lines) {
        auto it = blockRects.find(line.blockId);
        if (it == blockRects.end()) {
            blockRects.insert(line.blockId, line.box);
        } else {
            it.value() = it.value().united(line.box);
        }
    }

    model.lines.reserve(ocr.lines.size());
    for (const OcrLine& line : ocr.lines) {
        RenderLine render;
        render.lineId = line.lineId;
        render.source = line.text;
        render.box = line.box.intersected(QRect(QPoint(0, 0), model.imageSize));
        render.confidence = line.confidence;
        render.lowConfidence = line.confidence < 0.6;
        const BackgroundFill fill =
          sampleRingBackground(model.original, render.box, 5);
        render.background = fill;
        render.ink = findInkRect(model.original, render.box, fill.solid);
        render.patch =
          render.ink.adjusted(-2, -2, 2, 2).intersected(QRect(QPoint(0, 0), model.imageSize));
        if (fill.kind == BackgroundFill::Kind::Gradient) {
            // The ink box is tighter than the OCR box; extrapolate the gradient
            // to the patch that is actually painted rather than to the box.
            render.background = sampleRingBackground(
              model.original, render.box, 5, render.patch);
        }
        // Detector boxes already include some padding; the glyph height is the
        // honest measure of the original font size.
        render.fontSizePx = qBound<qreal>(8.0, render.ink.height() * 1.24, 220.0);
        render.alignment = alignmentFor(line, blockRects.value(line.blockId));
        const QColor originalInk =
          estimateTextColor(model.original, render.box, fill.solid);
        render.textColor = readableTextColor(originalInk, fill.solid);
        model.byLineId.insert(render.lineId, int(model.lines.size()));
        model.lines.append(render);
    }
    applyTranslations(&model, translations);
    model.layoutMs = clock.elapsed();
    return model;
}

void applyTranslations(RenderModel* model, const QHash<int, QString>& translations)
{
    if (model == nullptr) {
        return;
    }
    int translated = 0;
    for (RenderLine& line : model->lines) {
        const auto it = translations.find(line.lineId);
        if (it != translations.end() && !it.value().trimmed().isEmpty()) {
            line.translation = it.value().trimmed();
            line.hasTranslation = true;
            line.translatePending = false;
            ++translated;
        } else {
            line.translation.clear();
            line.hasTranslation = false;
        }
    }
    model->translated = translated;
}

QStringList splitTranslationAcrossLines(const QString& translated,
                                        const QVector<RenderLine>& lines,
                                        Language targetLanguage)
{
    QStringList result;
    const int lineCount = lines.size();
    result.reserve(lineCount);
    const QString trimmed = translated.trimmed();
    const QStringList tokens = tokenizeForLayout(trimmed);
    if (lineCount <= 0) {
        return result;
    }
    if (lineCount == 1) {
        result.append(trimmed);
        return result;
    }
    if (tokens.isEmpty()) {
        for (int i = 0; i < lineCount; ++i) {
            result.append(QString());
        }
        return result;
    }
    if (targetLanguage == Language::Unknown) {
        targetLanguage = detectLanguage(trimmed);
    }
    const QStringList families = fontFamiliesForLanguage(targetLanguage);
    const int total = tokens.size();
    // Distribute tokens by the ratio of the original line widths, not by how
    // many glyphs fit at the original size: the translation is usually
    // longer or shorter than the source, and what has to match is the share
    // of the paragraph each line occupies on screen.
    QFont measureFont;
    measureFont.setFamilies(families);
    measureFont.setPixelSize(qBound(6, qRound(lines.first().fontSizePx), 220));
    const QFontMetricsF measure(measureFont);
    const qreal wholeWidth = qMax<qreal>(1.0, measure.horizontalAdvance(trimmed));
    qreal totalLineWidth = 0.0;
    for (const RenderLine& line : lines) {
        totalLineWidth += qMax<qreal>(8.0, qreal(line.ink.width()));
    }
    int cursor = 0;
    qreal consumedLineWidth = 0.0;
    for (int lineIndex = 0; lineIndex < lineCount; ++lineIndex) {
        const int linesLeft = lineCount - lineIndex;
        if (cursor >= total) {
            result.append(QString());
            continue;
        }
        if (linesLeft == 1) {
            result.append(joinLayoutTokens(tokens, cursor, total, targetLanguage));
            cursor = total;
            continue;
        }
        const int tokensLeft = total - cursor;
        const qreal lineWidth = qMax<qreal>(8.0, qreal(lines.at(lineIndex).ink.width()));
        consumedLineWidth += lineWidth;
        const qreal targetCumulative =
          wholeWidth * consumedLineWidth / qMax<qreal>(1.0, totalLineWidth);
        int take = 0;
        qreal candidateWidth = 0.0;
        while (cursor + take < total) {
            // Leave at least one token for every remaining line.
            if (tokensLeft - (take + 1) < linesLeft - 1) {
                break;
            }
            // Cumulative width from the start of the paragraph, so the cut
            // happens where the running total reaches this line's share.
            const QString candidate =
              joinLayoutTokens(tokens, 0, cursor + take + 1, targetLanguage);
            candidateWidth = measure.horizontalAdvance(candidate);
            ++take;
            if (candidateWidth > targetCumulative + 0.5) {
                break; // closest cut: this token crosses the proportional share
            }
        }
        if (take <= 0) {
            take = 1;
        }
        // A closing punctuation mark never starts the next line.
        while (cursor + take < total &&
               tokensLeft - (take + 1) >= linesLeft - 1 &&
               isClosingPunctuation(tokens.at(cursor + take))) {
            ++take;
        }
        take = qBound(1, take, tokensLeft - (linesLeft - 1));
        result.append(joinLayoutTokens(tokens, cursor, cursor + take, targetLanguage));
        cursor += take;
    }
    return result;
}

QHash<int, QString> applyGroupTranslations(RenderModel* model,
                                           const QVector<TranslateItem>& plan,
                                           const QHash<int, QString>& groupTranslations,
                                           Language targetLanguage)
{
    QHash<int, QString> byLine;
    if (model == nullptr) {
        return byLine;
    }
    for (RenderLine& line : model->lines) {
        line.translation.clear();
        line.hasTranslation = false;
        line.translatePending = false;
    }
    for (const TranslateItem& item : plan) {
        if (!item.translate) {
            continue;
        }
        const QString translated = groupTranslations.value(item.groupId).trimmed();
        if (translated.isEmpty()) {
            continue;
        }
        QVector<RenderLine*> group;
        QVector<RenderLine> views;
        group.reserve(item.lineIds.size());
        for (int id : item.lineIds) {
            const auto it = model->byLineId.constFind(id);
            if (it != model->byLineId.constEnd() && it.value() >= 0 &&
                it.value() < model->lines.size()) {
                group.append(&model->lines[it.value()]);
            }
        }
        if (group.isEmpty()) {
            continue;
        }
        QStringList pieces;
        if (group.size() == 1) {
            pieces.append(translated);
        } else {
            for (const RenderLine* line : group) {
                views.append(*line);
            }
            pieces = splitTranslationAcrossLines(translated, views, targetLanguage);
        }
        for (int i = 0; i < group.size(); ++i) {
            const QString piece = i < pieces.size() ? pieces.at(i).trimmed() : QString();
            RenderLine* line = group.at(i);
            line->translation = piece;
            // Never clear a line without replacement text: if the split has no
            // words left for it, leave the original line visible instead of
            // turning the patch into an empty hole.
            line->hasTranslation = !piece.isEmpty();
            line->translatePending = false;
            if (line->hasTranslation) {
                byLine.insert(line->lineId, piece);
            }
        }
    }
    int translatedCount = 0;
    for (const RenderLine& line : model->lines) {
        if (line.hasTranslation) {
            ++translatedCount;
        }
    }
    model->translated = translatedCount;
    return byLine;
}

void paintTranslationOverlay(QPainter* painter,
                             const RenderModel& model,
                             const QRectF& target,
                             const QRect& visibleImage)
{
    if (painter == nullptr || !model.isValid() || target.isEmpty() ||
        !model.anyTranslated()) {
        return;
    }
    const qreal sx = target.width() / model.imageSize.width();
    const qreal sy = target.height() / model.imageSize.height();
    auto mapRect = [&](const QRect& r) {
        return QRectF(target.x() + r.x() * sx,
                      target.y() + r.y() * sy,
                      r.width() * sx,
                      r.height() * sy);
    };
    auto visible = [&](const RenderLine& line) {
        return visibleImage.isEmpty() || visibleImage.intersects(line.patch);
    };
    painter->save();
    // Layer 2: background repair patches for translated lines. The original
    // stays underneath the whole time; clearing a line means not painting its
    // patch, which is why toggling back is lossless.
    for (const RenderLine& line : model.lines) {
        if (!line.hasTranslation || !visible(line)) {
            continue;
        }
        paintBackground(painter, mapRect(line.patch), line.background);
    }
    // Layer 3: translated text as vector glyphs laid out per line.
    for (const RenderLine& line : model.lines) {
        if (!line.hasTranslation || !visible(line)) {
            continue;
        }
        paintLine(painter, line, mapRect(line.patch), qMin(sx, sy));
    }
    painter->restore();
}

void paintTranslated(QPainter* painter,
                     const RenderModel& model,
                     const QRectF& target,
                     bool showTranslation)
{
    if (painter == nullptr || !model.isValid() || target.isEmpty()) {
        return;
    }
    painter->save();
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter->drawImage(target, model.original);
    if (showTranslation) {
        paintTranslationOverlay(painter, model, target);
    }
    painter->restore();
}

QImage composeTranslated(const RenderModel& model, bool showTranslation)
{
    if (!model.isValid()) {
        return QImage();
    }
    QImage output = model.original.copy();
    QPainter painter(&output);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    if (showTranslation && model.anyTranslated()) {
        const qreal sx = 1.0;
        auto mapRect = [](const QRect& r) {
            return QRectF(r.x(), r.y(), r.width(), r.height());
        };
        for (const RenderLine& line : model.lines) {
            if (line.hasTranslation) {
                paintBackground(&painter, mapRect(line.patch), line.background);
            }
        }
        for (const RenderLine& line : model.lines) {
            if (line.hasTranslation) {
                paintLine(&painter, line, mapRect(line.patch), sx);
            }
        }
    }
    painter.end();
    return output;
}

QString translatedPlainText(const RenderModel& model)
{
    QStringList parts;
    for (const RenderLine& line : model.lines) {
        parts.append(line.hasTranslation ? line.translation : line.source);
    }
    return parts.join(QLatin1Char('\n'));
}

} // namespace translate
