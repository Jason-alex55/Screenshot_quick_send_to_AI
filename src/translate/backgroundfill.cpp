// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "backgroundfill.h"

#include <QHash>
#include <QPainter>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace translate {

namespace {

qreal srgbToLinear(qreal c)
{
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

qreal linearToSrgb(qreal c)
{
    c = qBound<qreal>(0.0, c, 1.0);
    return c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
}

// D65 reference white.
constexpr qreal kXn = 0.95047;
constexpr qreal kYn = 1.0;
constexpr qreal kZn = 1.08883;

qreal labF(qreal t)
{
    constexpr qreal delta = 6.0 / 29.0;
    if (t > delta * delta * delta) {
        return std::cbrt(t);
    }
    return t / (3.0 * delta * delta) + 4.0 / 29.0;
}

qreal labFInv(qreal t)
{
    constexpr qreal delta = 6.0 / 29.0;
    if (t > delta) {
        return t * t * t;
    }
    return 3.0 * delta * delta * (t - 4.0 / 29.0);
}

qreal medianOf(std::vector<qreal>* values)
{
    if (values->empty()) {
        return 0.0;
    }
    const size_t mid = values->size() / 2;
    std::nth_element(values->begin(), values->begin() + mid, values->end());
    qreal value = (*values)[mid];
    if (values->size() % 2 == 0) {
        const qreal low = *std::max_element(values->begin(), values->begin() + mid);
        value = (value + low) / 2.0;
    }
    return value;
}

struct RingPoint
{
    int x;
    int y;
    int side; // 0 top, 1 bottom, 2 left, 3 right
};

// Ring pixels: the band [outer] minus the text box itself. `textBox` is not
// sampled at all - the glyphs inside it would drag the "background" towards the
// text colour.
void collectRing(const QImage& image,
                 const QRect& textBox,
                 int ringPx,
                 std::vector<RingPoint>* points,
                 std::vector<QRgb>* colours)
{
    const QRect clip(QPoint(0, 0), image.size());
    const QRect outer = textBox.adjusted(-ringPx, -ringPx, ringPx, ringPx) & clip;
    const int step = ringPx > 4 ? 2 : 1;
    auto add = [&](int x, int y, int side) {
        if (x < outer.left() || x > outer.right() || y < outer.top() ||
            y > outer.bottom()) {
            return;
        }
        if (textBox.contains(x, y)) {
            return;
        }
        points->push_back({ x, y, side });
        colours->push_back(
          reinterpret_cast<const QRgb*>(image.constScanLine(y))[x]);
    };
    for (int y = outer.top(); y <= outer.bottom(); y += step) {
        for (int x = outer.left(); x <= outer.right(); x += step) {
            if (x >= textBox.left() && x <= textBox.right() &&
                y >= textBox.top() && y <= textBox.bottom()) {
                continue; // interior: skip without visiting pixel by pixel
            }
            int side;
            if (y < textBox.top()) {
                side = 0;
            } else if (y > textBox.bottom()) {
                side = 1;
            } else if (x < textBox.left()) {
                side = 2;
            } else {
                side = 3;
            }
            add(x, y, side);
        }
    }
}

LabColor medianLab(const std::vector<LabColor>& labs,
                   std::vector<qreal>* ls,
                   std::vector<qreal>* as,
                   std::vector<qreal>* bs)
{
    ls->clear();
    as->clear();
    bs->clear();
    ls->reserve(labs.size());
    as->reserve(labs.size());
    bs->reserve(labs.size());
    for (const LabColor& lab : labs) {
        ls->push_back(lab.l);
        as->push_back(lab.a);
        bs->push_back(lab.b);
    }
    return { medianOf(ls), medianOf(as), medianOf(bs) };
}

} // namespace

LabColor rgbToLab(const QColor& color)
{
    const qreal r = srgbToLinear(color.redF());
    const qreal g = srgbToLinear(color.greenF());
    const qreal b = srgbToLinear(color.blueF());
    const qreal x = (0.4124564 * r + 0.3575761 * g + 0.1804375 * b) / kXn;
    const qreal y = (0.2126729 * r + 0.7151522 * g + 0.0721750 * b) / kYn;
    const qreal z = (0.0193339 * r + 0.1191920 * g + 0.9503041 * b) / kZn;
    const qreal fx = labF(x);
    const qreal fy = labF(y);
    const qreal fz = labF(z);
    return { 116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz) };
}

QColor labToRgb(const LabColor& lab)
{
    const qreal fy = (lab.l + 16.0) / 116.0;
    const qreal fx = fy + lab.a / 500.0;
    const qreal fz = fy - lab.b / 200.0;
    const qreal x = kXn * labFInv(fx);
    const qreal y = kYn * labFInv(fy);
    const qreal z = kZn * labFInv(fz);
    const qreal r = 3.2404542 * x - 1.5371385 * y - 0.4985314 * z;
    const qreal g = -0.9692660 * x + 1.8760108 * y + 0.0415560 * z;
    const qreal b = 0.0556434 * x - 0.2040259 * y + 1.0572252 * z;
    const int red = qRound(linearToSrgb(r) * 255.0);
    const int green = qRound(linearToSrgb(g) * 255.0);
    const int blue = qRound(linearToSrgb(b) * 255.0);
    return QColor(qBound(0, red, 255), qBound(0, green, 255), qBound(0, blue, 255));
}

qreal labDistance(const LabColor& a, const LabColor& b)
{
    const qreal dl = a.l - b.l;
    const qreal da = a.a - b.a;
    const qreal db = a.b - b.b;
    return std::sqrt(dl * dl + da * da + db * db);
}

BackgroundFill sampleRingBackground(const QImage& source,
                                    const QRect& textBox,
                                    int ringPx,
                                    const QRect& paintRect)
{
    BackgroundFill fill;
    if (source.isNull() || textBox.isEmpty()) {
        return fill;
    }
    ringPx = qBound(3, ringPx, 8);
    const QImage image = source.format() == QImage::Format_RGB32
                           ? source
                           : source.convertToFormat(QImage::Format_RGB32);
    const QRect box = textBox.intersected(QRect(QPoint(0, 0), image.size()));
    if (box.isEmpty()) {
        return fill;
    }

    std::vector<RingPoint> points;
    std::vector<QRgb> colours;
    collectRing(image, box, ringPx, &points, &colours);
    fill.samples = int(points.size());
    if (points.empty()) {
        return fill; // box covers the whole image; caller's default stands
    }

    // Median in Lab per channel. Coordinates are converted once per unique
    // colour so a flat background costs one conversion, not thousands.
    std::vector<LabColor> labs;
    labs.reserve(points.size());
    QHash<QRgb, LabColor> cache;
    cache.reserve(128);
    std::vector<qreal> ls;
    std::vector<qreal> as;
    std::vector<qreal> bs;
    for (QRgb rgb : colours) {
        auto it = cache.find(rgb);
        if (it == cache.end()) {
            it = cache.insert(rgb, rgbToLab(QColor(rgb)));
        }
        labs.push_back(it.value());
    }
    const LabColor median = medianLab(labs, &ls, &as, &bs);
    fill.solid = labToRgb(median);

    // Spread: RMS distance from the median, plus the worst sample. A blank
    // background gives ~0; a gradient gives a steady value; a photo gives
    // large values and is treated as complex (never gradient-filled).
    qreal sumSq = 0.0;
    qreal maxDist = 0.0;
    for (const LabColor& lab : labs) {
        const qreal d = labDistance(lab, median);
        sumSq += d * d;
        maxDist = qMax(maxDist, d);
    }
    fill.spread = std::sqrt(sumSq / labs.size());
    fill.maxDistance = maxDist;

    // Side medians (used both for the gradient decision and the corners).
    std::array<std::vector<LabColor>, 4> sideLabs;
    for (size_t i = 0; i < points.size(); ++i) {
        sideLabs[size_t(points[i].side)].push_back(labs[i]);
    }
    LabColor sideMedian[4];
    for (int s = 0; s < 4; ++s) {
        sideMedian[s] = sideLabs[s].empty()
                          ? median
                          : medianLab(sideLabs[s], &ls, &as, &bs);
    }
    // Corners: the gradient in a screenshot almost always runs along one axis.
    // Averaging adjacent side medians (top+left)/2 would halve the variation
    // at the corners and visibly flatten the fill; instead the dominant axis
    // supplies the corner colours, with the weaker axis added on top.
    const qreal vertical = labDistance(sideMedian[0], sideMedian[1]);
    const qreal horizontal = labDistance(sideMedian[2], sideMedian[3]);
    // The side medians were sampled in the middle of the ring bands, which sit
    // ringPx beyond the box, while the patch only reaches a couple of pixels
    // past it. Stretching the medians across the patch would steepen the
    // gradient (a visible lighter/darker box). Extrapolate the line so the
    // value at the patch edges matches the real background there.
    auto mix = [](const LabColor& a, const LabColor& b, qreal t) {
        return LabColor{ a.l + (b.l - a.l) * t,
                         a.a + (b.a - a.a) * t,
                         a.b + (b.b - a.b) * t };
    };
    const qreal halfBand = (ringPx + 1) / 2.0;
    // Where the fill is actually painted: the patch (ink + 2 px) when the
    // caller knows it, otherwise the box grown by 2 px. Extrapolating to the
    // *painted* edges is what removes the visible box around gradient text.
    const QRect paint = paintRect.isNull() ? box.adjusted(-2, -2, 2, 2)
                                           : paintRect;
    LabColor topLeft;
    LabColor topRight;
    LabColor bottomLeft;
    LabColor bottomRight;
    if (vertical >= horizontal) {
        const qreal centreTop = box.top() - halfBand;
        const qreal centreBottom = box.bottom() + halfBand;
        const qreal span = qMax<qreal>(1.0, centreBottom - centreTop);
        const qreal tTop = qBound<qreal>(0.0, (paint.top() - centreTop) / span, 1.0);
        const qreal tBottom = qBound<qreal>(0.0, (paint.bottom() + 1 - centreTop) / span, 1.0);
        topLeft = topRight = mix(sideMedian[0], sideMedian[1], tTop);
        bottomLeft = bottomRight = mix(sideMedian[0], sideMedian[1], tBottom);
    } else {
        const qreal centreLeft = box.left() - halfBand;
        const qreal centreRight = box.right() + halfBand;
        const qreal span = qMax<qreal>(1.0, centreRight - centreLeft);
        const qreal tLeft = qBound<qreal>(0.0, (paint.left() - centreLeft) / span, 1.0);
        const qreal tRight = qBound<qreal>(0.0, (paint.right() + 1 - centreLeft) / span, 1.0);
        topLeft = bottomLeft = mix(sideMedian[2], sideMedian[3], tLeft);
        topRight = bottomRight = mix(sideMedian[2], sideMedian[3], tRight);
    }
    fill.topLeft = labToRgb(topLeft);
    fill.topRight = labToRgb(topRight);
    fill.bottomLeft = labToRgb(bottomLeft);
    fill.bottomRight = labToRgb(bottomRight);

    // Smooth gradient: noticeable variation across the sides, an overall
    // low-to-moderate spread, and the two opposite sides actually differ in a
    // consistent direction (not a photo with edges everywhere).
    const qreal topLeftToBottom = vertical;
    const qreal leftToRight = horizontal;
    const qreal directional = qMax(topLeftToBottom, leftToRight);
    const bool smooth = fill.spread >= 4.0 && fill.spread <= 26.0 &&
                        fill.maxDistance <= 3.2 * fill.spread &&
                        directional >= 4.0 && directional <= 70.0;
    if (smooth) {
        fill.kind = BackgroundFill::Kind::Gradient;
        fill.complex = false;
    } else {
        fill.kind = BackgroundFill::Kind::Solid;
        fill.complex = fill.spread > 26.0;
    }
    return fill;
}

QColor estimateTextColor(const QImage& source,
                         const QRect& textBox,
                         const QColor& background)
{
    if (source.isNull() || textBox.isEmpty()) {
        return QColor(Qt::black);
    }
    const QImage image = source.format() == QImage::Format_RGB32
                           ? source
                           : source.convertToFormat(QImage::Format_RGB32);
    const QRect box = textBox.intersected(QRect(QPoint(0, 0), image.size()));
    if (box.isEmpty()) {
        return QColor(Qt::black);
    }
    const LabColor bgLab = rgbToLab(background);
    struct Sample
    {
        qreal distance;
        LabColor lab;
    };
    std::vector<Sample> samples;
    const int stepX = qMax(1, box.width() / 96);
    const int stepY = qMax(1, box.height() / 32);
    for (int y = box.top(); y <= box.bottom(); y += stepY) {
        const QRgb* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = box.left(); x <= box.right(); x += stepX) {
            const LabColor lab = rgbToLab(QColor(row[x]));
            const qreal distance = labDistance(lab, bgLab);
            if (distance > 12.0) {
                samples.push_back({ distance, lab });
            }
        }
    }
    if (samples.empty()) {
        // No glyph pixels stand out: pick a readable colour against the bg.
        return bgLab.l > 60.0 ? QColor(Qt::black) : QColor(Qt::white);
    }
    // The glyph cores are the pixels farthest from the background. Take the
    // top quarter by distance and use their median colour.
    std::sort(samples.begin(), samples.end(), [](const Sample& a, const Sample& b) {
        return a.distance > b.distance;
    });
    const size_t keep = qMax<size_t>(1, samples.size() / 4);
    samples.resize(keep);
    std::vector<qreal> ls;
    std::vector<qreal> as;
    std::vector<qreal> bs;
    ls.reserve(keep);
    as.reserve(keep);
    bs.reserve(keep);
    for (const Sample& sample : samples) {
        ls.push_back(sample.lab.l);
        as.push_back(sample.lab.a);
        bs.push_back(sample.lab.b);
    }
    return labToRgb({ medianOf(&ls), medianOf(&as), medianOf(&bs) });
}

BoxBackground analyzeBoxBackground(const QImage& image,
                                   const QRect& textBox,
                                   int expandPx,
                                   int ringPx)
{
    BoxBackground result;
    const QRect clip(QPoint(0, 0), image.size());
    result.patch = textBox.adjusted(-expandPx, -expandPx, expandPx, expandPx) & clip;
    result.fill = sampleRingBackground(image, textBox, ringPx);
    result.textColor = estimateTextColor(image, textBox, result.fill.solid);
    return result;
}

QImage repairTextPatch(const QImage& image, const QRect& patch,
                       const BackgroundFill& fill, const QColor& ink)
{
    if (patch.isEmpty() || !image.rect().contains(patch) ||
        image.format() != QImage::Format_RGB32 ||
        qint64(patch.width()) * patch.height() > 512 * 1024) {
        return {};
    }
    const int w = patch.width(), h = patch.height();
    const QRgb bg = fill.solid.rgb(), fg = ink.rgb();
    auto distance = [](QRgb a, QRgb b) {
        return qMax(qAbs(qRed(a) - qRed(b)),
                    qMax(qAbs(qGreen(a) - qGreen(b)), qAbs(qBlue(a) - qBlue(b))));
    };
    const int contrast = distance(fg, bg);
    if (contrast < 24) {
        return {};
    }
    auto sample = [&](int x, int y) {
        return reinterpret_cast<const QRgb*>(
          image.constScanLine(patch.y() + y))[patch.x() + x];
    };
    // A long, continuous rule at a box edge is not part of the glyphs.
    QVector<bool> ruleX(w), ruleY(h);
    bool rules = false;
    for (int x = 0; x < w; ++x) {
        if (x >= 3 && x < w - 3) continue;
        int count = 0;
        for (int y = 0; y < h; ++y)
            count += distance(sample(x, y), bg) > 19;
        if (h >= 9 && count >= h * 0.95) rules = ruleX[x] = true;
    }
    for (int y = 0; y < h; ++y) {
        if (y >= 3 && y < h - 3) continue;
        int count = 0;
        for (int x = 0; x < w; ++x)
            count += distance(sample(x, y), bg) > 19;
        if (w >= 10 && count >= w * 0.96) rules = ruleY[y] = true;
    }
    if (!rules && (fill.kind == BackgroundFill::Kind::Gradient ||
                   (!fill.complex && fill.spread < 3 && fill.maxDistance < 12)))
        return {};
    QImage output = image.copy(patch);
    if (output.isNull()) return {};
    // A pixel on the background-to-ink colour ramp can be an antialiased
    // edge. Grow that mask one pixel, never across a border.
    QVector<quint8> mask(w * h);
    const int tolerance = qBound(12, contrast / 5, 42);
    auto mix = [](QRgb a, QRgb b, qreal t) {
        return qRgb(qRound(qRed(a) + (qRed(b) - qRed(a)) * t),
                    qRound(qGreen(a) + (qGreen(b) - qGreen(a)) * t),
                    qRound(qBlue(a) + (qBlue(b) - qBlue(a)) * t));
    };
    int marked = 0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (ruleX[x] || ruleY[y]) continue;
            const QRgb p = sample(x, y);
            const qreal t = qMin(1., distance(p, bg) / qreal(contrast));
            if (t < 0.15 || distance(p, mix(bg, fg, t)) > tolerance) continue;
            ++marked;
            for (int yy = qMax(0, y - 1); yy <= qMin(h - 1, y + 1); ++yy)
                for (int xx = qMax(0, x - 1); xx <= qMin(w - 1, x + 1); ++xx)
                    if (!ruleX[xx] && !ruleY[yy]) mask[yy * w + xx] = 1;
        }
    }
    if (!rules && (marked < 3 || marked > w * h * 0.7)) return {};
    // Interpolate between clean samples on opposite sides of each stroke.
    // Prefer the axis with the least colour discontinuity, then proximity.
    const int radius = qBound(4, h / 2, 16);
    for (int y = 0; y < h; ++y) {
        auto* row = reinterpret_cast<QRgb*>(output.scanLine(y));
        for (int x = 0; x < w; ++x) {
            if (ruleX[x] || ruleY[y] || (marked >= 3 && !mask[y * w + x])) continue;
            QRgb best = bg;
            int score = 1000;
            auto along = [&](int dx, int dy) {
                auto offset = [&](int sign) {
                    for (int k = 1; k <= radius; ++k) {
                        const int xx = x + dx * sign * k, yy = y + dy * sign * k;
                        if (xx < 0 || xx >= w || yy < 0 || yy >= h ||
                            ruleX[xx] || ruleY[yy]) break;
                        if (!mask[yy * w + xx]) return k;
                    }
                    return 0;
                };
                const int a = offset(-1), b = offset(1);
                if (!a || !b) return;
                const QRgb lo = sample(x - dx * a, y - dy * a);
                const QRgb hi = sample(x + dx * b, y + dy * b);
                const int cost = distance(lo, hi) + a + b;
                if (cost < score) {
                    score = cost;
                    best = mix(lo, hi, qreal(a) / (a + b));
                }
            };
            along(1, 0);
            along(0, 1);
            row[x] = best;
        }
    }
    return output;
}

void paintBackground(QPainter* painter,
                     const QRectF& target,
                     const BackgroundFill& fill)
{
    if (painter == nullptr || target.isEmpty()) {
        return;
    }
    if (fill.kind == BackgroundFill::Kind::Solid || fill.samples == 0) {
        painter->fillRect(target, fill.solid);
        return;
    }
    // Bilinear: a 2x2 image of the corner colours stretched over the patch with
    // smooth transformation. Drawing it into a clip keeps the antialiasing
    // from bleeding past the patch into neighbouring content.
    QImage corners(2, 2, QImage::Format_RGB32);
    corners.setPixelColor(0, 0, fill.topLeft);
    corners.setPixelColor(1, 0, fill.topRight);
    corners.setPixelColor(0, 1, fill.bottomLeft);
    corners.setPixelColor(1, 1, fill.bottomRight);
    painter->save();
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter->drawImage(target, corners);
    painter->restore();
}

} // namespace translate
