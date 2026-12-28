// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "translationlayout.h"

#include "textanalysis.h"

#include <QElapsedTimer>
#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QSet>
#include <QTextBoundaryFinder>
#include <QtMath>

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

QFont lineFont(const RenderLine& line, int px, qreal spacing = 0)
{
    QFont font;
    font.setFamilies(fontFamiliesFor(line.translation));
    font.setStyleStrategy(QFont::PreferAntialias);
    font.setWeight(line.bold ? QFont::DemiBold : QFont::Normal);
    font.setPixelSize(px);
    font.setLetterSpacing(QFont::AbsoluteSpacing, spacing);
    return font;
}

FittedText fitRow(const RenderLine& line, const QString& text, const QRectF& rect,
                  int firstPx, int minimumPx)
{
    FittedText fit;
    if (text.isEmpty() || rect.isEmpty()) return fit;
    int px = firstPx;
    while (px >= minimumPx) {
        QFont font = lineFont(line, px);
        const QFontMetricsF natural(font);
        const qreal width = natural.horizontalAdvance(text);
        const qreal spacing = qBound(-0.055 * px,
          (rect.width() - width) / qMax(1, int(text.size()) - 1), 0.);
        font.setLetterSpacing(QFont::AbsoluteSpacing, spacing);
        const QFontMetricsF metrics(font);
        const QRectF ink = metrics.tightBoundingRect(text);
        if (!ink.isEmpty() && ink.width() <= rect.width() + 0.5 &&
            ink.height() <= rect.height() + 0.5) {
            qreal x = rect.left();
            if (line.alignment & Qt::AlignHCenter)
                x = rect.center().x() - ink.width() / 2;
            else if (line.alignment & Qt::AlignRight)
                x = rect.right() - ink.width();
            fit.displayText = text;
            fit.pixelSize = px;
            fit.letterSpacing = spacing;
            fit.baseline = { x - ink.left(), rect.center().y() - ink.center().y() };
            fit.glyphs = ink.translated(fit.baseline);
            fit.bounds = { x, rect.y(), ink.width(), rect.height() };
            fit.fits = true;
            return fit;
        }
        if (px == minimumPx) break;
        const qreal ratio = qMin(rect.width() / qMax(1., ink.width()),
                                 rect.height() / qMax(1., ink.height()));
        px = qMax(minimumPx, qMin(px - 1, qCeil(px * ratio)));
    }
    return fit;
}

int colorGap(QRgb a, QRgb b)
{
    return qMax(qAbs(qRed(a) - qRed(b)),
                qMax(qAbs(qGreen(a) - qGreen(b)), qAbs(qBlue(a) - qBlue(b))));
}

// Stop at the first non-background pixel, including icons and rules which
// are invisible to OCR. Never borrow space from the next recognized item.
int freeMargin(const QImage& image, const QRect& rect, QRgb bg,
               int dx, int dy, int limit)
{
    for (int n = 1; n <= limit; ++n) {
        QRect strip = rect.translated(dx * n, dy * n);
        if (dx < 0) strip.setRight(strip.left());
        if (dx > 0) strip.setLeft(strip.right());
        if (dy > 0) strip.setTop(strip.bottom());
        if (dy < 0) strip.setBottom(strip.top());
        if (!image.rect().contains(strip)) return n - 1;
        for (int y = strip.top(); y <= strip.bottom(); ++y) {
            const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
            for (int x = strip.left(); x <= strip.right(); ++x)
                if (colorGap(row[x], bg) > 16) return n - 1;
        }
    }
    return limit;
}

void inferStyle(RenderLine& line, const QImage& image, const QColor& ink,
                int typicalHeight)
{
    const QRect r = line.ink;
    const QRgb bg = line.background.solid.rgb();
    const int threshold = qMax(25, colorGap(bg, ink.rgb()) / 2);
    int strong = 0, samples = 0;
    for (int y = r.top(); y <= r.bottom(); y += qMax(1, r.height() / 40)) {
        const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = r.left(); x <= r.right(); x += qMax(1, r.width() / 160)) {
            ++samples;
            strong += colorGap(row[x], bg) >= threshold;
        }
    }
    const bool heading = r.height() > typicalHeight * 1.32 && line.source.size() < 80;
    line.bold = !line.background.complex && samples &&
                strong > samples * (heading ? 0.22 : 0.36);
    if (line.alignment != Qt::AlignLeft || line.source.size() > 32) return;
    const int limit = qBound(16, r.height() * 4, 128);
    const int left = freeMargin(image, r, bg, -1, 0, limit);
    const int right = freeMargin(image, r, bg, 1, 0, limit);
    if (left >= 4 && right >= 4 && qMax(left, right) < limit &&
        qAbs(left - right) <= qMax(2, r.height() / 4))
        line.alignment = Qt::AlignHCenter;
    else if (right >= 2 && right <= r.height() && left > right * 3 &&
             left >= r.height() * 2)
        line.alignment = Qt::AlignRight;
}

QRect availableArea(const RenderModel& model, const RenderLine& line, int extra, bool wrapped)
{
    const QRect r = line.ink;
    const QRgb bg = line.background.solid.rgb();
    if (line.background.complex) return r;
    const int cap = wrapped ? r.height() : qMin(144, qMin(6 * r.height(), r.width() + r.height()));
    const int limit = extra ? qMin(extra + 3, cap + 3) : 0;
    int left = 0, right = 0;
    if (!wrapped && line.alignment != Qt::AlignLeft)
        left = qMax(0, freeMargin(model.original, r, bg, -1, 0, limit) - 3);
    if (wrapped || line.alignment != Qt::AlignRight)
        right = qMax(0, freeMargin(model.original, r, bg, 1, 0, limit) - 3);
    // Reserve the other half of the gap for a neighbour that may also grow.
    for (const auto& other : model.lines) {
        if (!left && !right) break;
        const QRect b = other.patch.united(other.textArea);
        if (&other == &line || b.bottom() < r.top() || b.top() > r.bottom()) continue;
        if (b.intersects(r)) {
            if (b.left() <= r.left()) left = 0;
            if (b.right() >= r.right()) right = 0;
        }
        if (b.left() > r.right()) right = qMin(right, (b.left() - r.right()) / 2);
        if (b.right() < r.left()) left = qMin(left, (r.left() - b.right()) / 2);
    }
    if (!wrapped && line.alignment == Qt::AlignHCenter)
        left = right = qMin(qMin(left, right), (extra + 1) / 2);
    QRect area = r.adjusted(-left, 0, right, 0);
    int top = qMax(0, freeMargin(model.original, area, bg, 0, -1, 3) - 1);
    // Extra lines are only useful in an isolated region. Never turn one
    // row of a paragraph or table into a block spanning the next row.
    const bool canWrap = !wrapped && area.width() < r.width() + extra;
    const int maxBottom = canWrap ? r.height() + 6 : 3;
    int bottom = qMax(0, freeMargin(model.original, area, bg, 0, 1, maxBottom) - 1);
    for (const auto& other : model.lines) {
        const QRect b = other.patch.united(other.textArea);
        if (&other == &line) continue;
        if (b.right() < area.left() || b.left() > area.right()) {
            if (b.bottom() >= r.top() && b.top() <= r.bottom())
                bottom = qMin(bottom, 2);
            continue;
        }
        if (b.intersects(area)) {
            if (b.top() <= area.top()) top = 0;
            if (b.bottom() >= area.bottom()) bottom = 0;
        }
        if (b.top() > area.bottom()) bottom = qMin(bottom, qMax(0, b.top() - area.bottom() - 3));
        if (b.bottom() < area.top()) top = qMin(top, qMax(0, area.top() - b.bottom() - 1));
    }
    return area.adjusted(0, -top, 0, bottom);
}

void layoutRows(RenderModel* model, const QSet<int>& wrappedIds = {})
{
    for (auto& line : model->lines) {
        line.rows.clear();
        line.textArea = {};
    }
    for (auto& line : model->lines) {
        if (!line.hasTranslation || line.ink.isEmpty()) continue;
        const QString text = line.translation.trimmed();
        const int desired = qBound(8, qRound(line.fontSizePx), 220);
        const int floor = qMin(desired, qBound(8, desired / 2, 10));
        const QFontMetricsF metrics(lineFont(line, desired));
        const int extra = qMax(0, qCeil(metrics.horizontalAdvance(text)) - line.ink.width());
        const bool wrapped = wrappedIds.contains(line.lineId);
        const QRect area = availableArea(*model, line, extra, wrapped);
        QRect first = area;
        first.setBottom(qMin(area.bottom(), line.ink.bottom() + 2));
        auto fitted = fitRow(line, text, first, desired, floor);
        if (!wrapped && (!fitted.fits || fitted.pixelSize < desired * 0.78) &&
            area.height() >= 2 * floor + 2 && extra > 0) {
            QVector<RenderLine> halves(2, line);
            for (auto& half : halves) half.ink = area;
            const auto parts = splitTranslationAcrossLines(text, halves, Language::Unknown);
            const int height = (area.height() - 2) / 2;
            QRect upper = area;
            upper.setHeight(height);
            auto a = fitRow(line, parts[0], upper, desired, floor);
            auto b = fitRow(line, parts[1], upper.translated(0, height + 2),
                            desired, floor);
            const int px = qMin(a.pixelSize, b.pixelSize);
            if (px > fitted.pixelSize) {
                a = fitRow(line, parts[0], upper, px, px);
                b = fitRow(line, parts[1], upper.translated(0, height + 2), px, px);
                if (a.fits && b.fits) {
                    line.rows = { a, b };
                    line.textArea = area;
                }
            }
        }
        if (line.rows.isEmpty()) {
            if (fitted.fits) line.rows.append(fitted);
            line.textArea = first;
        }
        if (line.repair.isNull() && !line.rows.isEmpty())
            line.repair = repairTextPatch(model->original, line.patch,
                                          line.background, line.textColor);
    }
}

} // namespace

FittedText fitTranslationText(const RenderLine& line, const QRectF& patchTarget, qreal scale)
{
    const int px = qMax(1, qRound(line.fontSizePx * scale));
    return fitRow(line, line.translation.trimmed(), textRectFor(line, patchTarget, scale),
                  px, qMin(px, qMax(1, qRound(8 * scale))));
}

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

    QVector<int> heights;
    for (const auto& line : ocr.lines) heights.append(line.box.height());
    std::sort(heights.begin(), heights.end());
    const int typicalHeight = heights.value(heights.size() / 2);
    model.lines.reserve(ocr.lines.size());
    for (const OcrLine& line : ocr.lines) {
        RenderLine render;
        render.lineId = line.lineId;
        render.source = line.text;
        render.box = line.box.intersected(QRect(QPoint(0, 0), model.imageSize));
        if (render.box.isEmpty()) continue;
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
        const qreal emRatio = detectLanguage(line.text) == Language::English ? 1.25 : 1.10;
        render.fontSizePx = qBound<qreal>(8.0, render.ink.height() * emRatio, 220.0);
        render.alignment = alignmentFor(line, blockRects.value(line.blockId));
        const QColor originalInk =
          estimateTextColor(model.original, render.box, fill.solid);
        inferStyle(render, model.original, originalInk, typicalHeight);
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
        line.clearOnly = false;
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
    layoutRows(model);
    for (auto& line : model->lines) {
        if (line.hasTranslation && line.rows.isEmpty()) {
            line.hasTranslation = false;
            line.translation.clear();
            --translated;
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
    if (lineCount <= 0) {
        return result;
    }
    if (lineCount == 1) {
        result.append(trimmed);
        return result;
    }
    if (trimmed.isEmpty()) {
        for (int i = 0; i < lineCount; ++i) {
            result.append(QString());
        }
        return result;
    }
    if (targetLanguage == Language::Unknown) {
        targetLanguage = detectLanguage(trimmed);
    }
    // Keep slices of the original string. Reconstructing words with guessed
    // spaces used to turn paths, shortcuts and decimal numbers into new text.
    QFont font;
    font.setFamilies(fontFamiliesForLanguage(targetLanguage));
    font.setPixelSize(qBound(8, qRound(lines.first().fontSizePx), 220));
    font.setBold(lines.first().bold);
    const QFontMetricsF measure(font);
    QTextBoundaryFinder finder(QTextBoundaryFinder::Line, trimmed);
    QVector<int> cuts{ 0 };
    QVector<qreal> widths{ 0. };
    for (int end = finder.toNextBoundary(); end > 0; end = finder.toNextBoundary()) {
        const auto chunk = trimmed.mid(cuts.last(), end - cuts.last());
        widths.append(widths.last() + measure.horizontalAdvance(chunk));
        cuts.append(end);
    }
    qreal remainingWidth = 0;
    for (const auto& line : lines) remainingWidth += qMax(1, line.ink.width());
    int start = 0;
    for (const auto& line : lines) {
        const qreal width = qMax(1, line.ink.width());
        const qreal goal = widths[start] + (widths.last() - widths[start]) *
                           width / qMax(1., remainingWidth);
        int end = start;
        if (end + 1 < cuts.size()) {
            ++end;
            while (end + 1 < cuts.size() &&
                   qAbs(widths[end + 1] - goal) <= qAbs(widths[end] - goal)) ++end;
        }
        if (remainingWidth <= width) end = int(cuts.size()) - 1;
        result.append(trimmed.mid(cuts[start], cuts[end] - cuts[start]).trimmed());
        start = end;
        remainingWidth -= width;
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
        line.clearOnly = false;
        line.hasTranslation = false;
        line.translatePending = false;
    }
    QSet<int> wrappedIds;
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
                wrappedIds.insert(line->lineId);
                views.append(*line);
            }
            pieces = splitTranslationAcrossLines(translated, views, targetLanguage);
        }
        for (int i = 0; i < group.size(); ++i) {
            const QString piece = i < pieces.size() ? pieces.at(i).trimmed() : QString();
            RenderLine* line = group.at(i);
            line->translation = piece;
            line->clearOnly = piece.isEmpty();
            if (line->clearOnly && line->repair.isNull())
                line->repair = repairTextPatch(model->original, line->patch,
                                               line->background, line->textColor);
            line->hasTranslation = !piece.isEmpty();
            line->translatePending = false;
            if (line->hasTranslation) {
                byLine.insert(line->lineId, piece);
            }
        }
    }
    layoutRows(model, wrappedIds);
    // Either the entire paragraph is readable or the underlying screenshot
    // stays intact. Never erase the tail of an incomplete translation.
    for (const auto& item : plan) {
        QVector<RenderLine*> group;
        int commonSize = 220;
        bool complete = true;
        for (int id : item.lineIds) {
            const int index = model->byLineId.value(id, -1);
            if (index < 0) continue;
            auto& line = model->lines[index];
            if (!line.hasTranslation && !line.clearOnly) continue;
            group.append(&line);
            if (line.clearOnly) continue;
            if (line.rows.isEmpty()) complete = false;
            else commonSize = qMin(commonSize, line.rows.first().pixelSize);
        }
        if (!complete) {
            for (auto* line : group) {
                byLine.remove(line->lineId);
                line->rows.clear();
                line->translation.clear();
                line->hasTranslation = line->clearOnly = false;
            }
        } else if (group.size() > 1) {
            // A wrapped paragraph has one left margin. Align its actual ink
            // within each original row without mutating the source style.
            for (auto* line : group) {
                if (line->clearOnly) continue;
                RenderLine style = *line;
                style.alignment = Qt::AlignLeft;
                const auto row = fitRow(style, line->translation, line->textArea,
                                        commonSize, commonSize);
                if (row.fits) line->rows = { row };
            }
        }
    }
    model->translated = int(byLine.size());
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
    painter->save();
    painter->translate(target.topLeft());
    painter->scale(sx, sy);
    painter->setClipRect(model.original.rect(), Qt::IntersectClip);
    auto visible = [&](const RenderLine& line) {
        return visibleImage.isEmpty() ||
               visibleImage.intersects(line.patch.united(line.textArea));
    };
    for (const RenderLine& line : model.lines) {
        if ((!line.clearOnly && line.rows.isEmpty()) || !visible(line)) continue;
        if (line.repair.isNull())
            paintBackground(painter, line.patch, line.background);
        else
            painter->drawImage(line.patch, line.repair, line.repair.rect());
    }
    for (const RenderLine& line : model.lines) {
        if (line.rows.isEmpty() || !visible(line)) continue;
        painter->save();
        painter->setClipRect(line.textArea, Qt::IntersectClip);
        painter->setPen(line.textColor);
        for (const auto& row : line.rows) {
            painter->setFont(lineFont(line, row.pixelSize, row.letterSpacing));
            painter->drawText(row.baseline, row.displayText);
        }
        painter->restore();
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
    if (showTranslation)
        paintTranslationOverlay(&painter, model, output.rect());
    painter.end();
    return output;
}

QString translatedPlainText(const RenderModel& model)
{
    QStringList parts;
    for (const RenderLine& line : model.lines) {
        if (line.clearOnly) continue;
        parts.append(line.hasTranslation ? line.translation : line.source);
    }
    return parts.join(QLatin1Char('\n'));
}

} // namespace translate
