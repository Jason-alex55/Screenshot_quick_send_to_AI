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

QStringList fontFamiliesFor(const QString& text)
{
    switch (detectLanguage(text)) {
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
    if (line.translation.isEmpty() || patchTarget.isEmpty()) {
        return result;
    }
    const QRectF rect = insetForText(patchTarget, scale);
    if (rect.width() < 2 || rect.height() < 2) {
        return result;
    }
    QFont font;
    font.setFamilies(fontFamiliesFor(line.translation));
    font.setStyleStrategy(QFont::PreferAntialias);
    const qreal basePx = qMax<qreal>(6.0, line.fontSizePx * scale);
    const qreal minPx = qMax<qreal>(4.0, basePx * 0.38);
    const int flags = int(line.alignment) | Qt::AlignVCenter | Qt::TextWordWrap;
    qreal px = basePx;
    while (true) {
        const int pixel = qMax(4, int(std::lround(px)));
        font.setPixelSize(pixel);
        const QFontMetricsF metrics(font);
        const QRectF needed = metrics.boundingRect(rect, flags, line.translation);
        result.pixelSize = pixel;
        result.bounds = needed;
        if (needed.height() <= rect.height() + 0.5 &&
            needed.width() <= rect.width() + 0.5) {
            result.fits = true;
            break;
        }
        if (px <= minPx) {
            result.fits = false;
            break;
        }
        px = qMax(minPx, px * 0.92 - 0.25);
    }
    return result;
}

namespace {

// One translated line: fitTranslationText chooses the font size, then the text
// is drawn from the QString at paint time - nothing is baked into the model.
void paintLine(QPainter* painter,
               const RenderLine& line,
               const QRectF& patchTarget,
               qreal scale)
{
    if (line.translation.isEmpty() || patchTarget.isEmpty()) {
        return;
    }
    const QRectF rect = insetForText(patchTarget, scale);
    if (rect.width() < 2 || rect.height() < 2) {
        return;
    }
    const FittedText fitted = fitTranslationText(line, patchTarget, scale);
    QFont font;
    font.setFamilies(fontFamiliesFor(line.translation));
    font.setStyleStrategy(QFont::PreferAntialias);
    font.setPixelSize(qMax(4, fitted.pixelSize));
    const int flags = int(line.alignment) | Qt::AlignVCenter | Qt::TextWordWrap;
    painter->save();
    painter->setClipRect(rect, Qt::IntersectClip);
    painter->setFont(font);
    painter->setPen(line.textColor);
    painter->drawText(rect, flags, line.translation);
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
