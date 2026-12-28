// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QColor>
#include <QImage>
#include <QRect>

namespace translate {

struct LabColor
{
    qreal l{ 0 };
    qreal a{ 0 };
    qreal b{ 0 };
};

LabColor rgbToLab(const QColor& color);
QColor labToRgb(const LabColor& lab);
qreal labDistance(const LabColor& a, const LabColor& b);

// How the original text box's surroundings look, sampled from a ring just
// outside the box (never from inside it, because the inside holds glyph pixels).
struct BackgroundFill
{
    enum class Kind
    {
        Solid,    // ring is one colour: fill with the Lab median
        Gradient  // ring changes smoothly from side to side: bilinear fill
    };
    Kind kind{ Kind::Solid };
    QColor solid{ Qt::white };
    // Corner colours for the Gradient case, in image orientation.
    QColor topLeft{ Qt::white };
    QColor topRight{ Qt::white };
    QColor bottomLeft{ Qt::white };
    QColor bottomRight{ Qt::white };
    qreal spread{ 0 };      // RMS Lab distance of ring samples from the median
    qreal maxDistance{ 0 }; // largest distance from the median
    int samples{ 0 };
    bool complex{ false };  // details right next to the box: median fallback
};

struct BoxBackground
{
    QRect patch; // area to cover: text box grown by a small margin, in image px
    BackgroundFill fill;
    QColor textColor{ Qt::black }; // estimated original glyph colour
};

// Samples the ring around `textBox` and decides solid vs gradient.
// `ringPx` is clamped to 3..8; the interior of `textBox` is never sampled.
// `paintRect` (optional) is where the fill will actually be painted; when
// given, gradient corner colours are extrapolated to that rectangle's edges so
// the fill lines up with the surrounding gradient instead of stretching the
// ring's values across a different span. Empty means textBox grown by 2 px.
BackgroundFill sampleRingBackground(const QImage& image,
                                    const QRect& textBox,
                                    int ringPx = 5,
                                    const QRect& paintRect = QRect());

// Estimated original text colour: median of the pixels inside the box that are
// farthest from the background colour (the glyph cores).
QColor estimateTextColor(const QImage& image,
                         const QRect& textBox,
                         const QColor& background);

// Whole analysis for one text line: patch rect (box + expand, clamped), fill,
// text colour.
BoxBackground analyzeBoxBackground(const QImage& image,
                                   const QRect& textBox,
                                   int expandPx = 2,
                                   int ringPx = 5);

// Restore only likely strokes on non-uniform backgrounds. An empty image
// requests the usual solid/gradient fill. Input is the model's RGB32 image.
QImage repairTextPatch(const QImage& image, const QRect& patch,
                       const BackgroundFill& fill, const QColor& ink);

// Paints the fill into `target` (the mapped patch rectangle in device
// coordinates). `qreal scale` lets gradient sampling stay crisp on hidpi.
void paintBackground(QPainter* painter,
                     const QRectF& target,
                     const BackgroundFill& fill);

} // namespace translate
