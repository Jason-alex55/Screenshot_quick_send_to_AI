// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "scrollmatcher.h"

#include <QColor>
#include <QPainter>
#include <QStringList>

#include <algorithm>
#include <limits>

namespace scroll {

namespace {

// Grayscale byte for a pixel. Integer weights instead of QColor: this runs
// millions of times per capture tick.
inline quint8 grayOf(QRgb pixel)
{
    return static_cast<quint8>((qRed(pixel) * 77 + qGreen(pixel) * 150 +
                                qBlue(pixel) * 29) >>
                               8);
}

qreal rowDifference(const RowSignature& a,
                    const RowSignature& b,
                    int y,
                    int columnStride)
{
    if (y < 0 || y >= b.height || y >= a.height) {
        return 255.0;
    }
    const quint8* ra = a.row(y);
    const quint8* rb = b.row(y);
    qint64 sum = 0;
    qint64 count = 0;
    for (int c = 0; c < b.columns; c += columnStride) {
        sum += qAbs(static_cast<int>(ra[c]) - static_cast<int>(rb[c]));
        ++count;
    }
    return count > 0 ? qreal(sum) / count : 255.0;
}

struct Score
{
    int dy{ 0 };
    qreal residual{ 255.0 };
    qreal runnerUp{ 255.0 };
    qreal rowMatchRatio{ 0.0 }; // share of overlap rows agreeing at rowTolerance
    int edgeTop{ 0 };           // disagreeing run at the top of the overlap
    int edgeBottom{ 0 };        // disagreeing run at the bottom
    qreal contentResidual{ 255.0 }; // difference between the edge runs
    bool edgesOnly{ false };    // every disagreeing row is in an edge run
    bool boundary{ false };     // the winner sits at the largest offset searched
};

// Scores every offset in [1, maxShift] over the rows the two frames really share.
//
// The rows compared are the *content* rows of both frames: the fixed bands the
// caller declared (ignoreTop/ignoreBottom) are skipped, and so is the strip the
// previous frame has below the new frame's bottom. A fixed header would otherwise
// score the same for every offset and flatten the whole ranking.
qreal scoreOffset(const RowSignature& prev,
                  const RowSignature& next,
                  int dy,
                  int ignoreTop,
                  int ignoreBottom,
                  int rowStride,
                  int columnStride,
                  qint64* sampleCount = nullptr)
{
    const int height = next.height;
    const int yLo = qMax(ignoreTop, 0);
    const int yHi = qMin(height - ignoreBottom - dy, height - ignoreBottom);
    qint64 sum = 0;
    qint64 count = 0;
    for (int y = yLo; y < yHi; y += rowStride) {
        const int prevRow = y + dy;
        const quint8* rp = prev.row(prevRow);
        const quint8* rn = next.row(y);
        for (int c = 0; c < next.columns; c += columnStride) {
            sum += qAbs(static_cast<int>(rp[c]) - static_cast<int>(rn[c]));
            ++count;
        }
    }
    if (sampleCount != nullptr) {
        *sampleCount = count;
    }
    return count > 0 ? qreal(sum) / count : 255.0;
}

// Per-row agreement of a candidate offset: the share of overlapping rows whose
// mean absolute difference stays under `tolerance`. This is the test that tells a
// real scroll from a coincidence - a page of repetitive paragraphs can produce a
// Where the disagreement is, not just how much of it there is.
//
// The rows of one frame compared with the rows of the other at a candidate offset
// fall into three groups: those that agree, those that disagree in a run touching
// the top or bottom of the overlap, and those that disagree in the middle. The
// middle is the discriminating part: a page full of fixed chrome (a browser
// toolbar, a chat input box) disagrees only at the edges, while a wrong offset -
// or two different pages - disagrees somewhere in the middle too.
struct OverlapVerdict
{
    int rows{ 0 };        // rows compared
    int bad{ 0 };         // rows whose mean difference exceeds the tolerance
    int leadingBad{ 0 };  // bad run starting at the top of the overlap
    int trailingBad{ 0 }; // bad run ending at the bottom of the overlap
    // Mean difference of the rows *between* the edge runs. This is the number
    // that decides whether the scroll was really found: inside the content the
    // pixels are identical at the right offset, so anything above a few units
    // means the offset is wrong and the edges are a coincidence.
    qreal contentResidual{ 255.0 };

    qreal agreement() const { return rows > 0 ? qreal(rows - bad) / rows : 0.0; }
    // Every bad row is part of an edge run: nothing is wrong in the middle.
    bool edgesOnly() const { return bad > 0 && bad <= leadingBad + trailingBad; }
};

qreal rowMeanDifference(const RowSignature& prev,
                        const RowSignature& next,
                        int y,
                        int dy)
{
    if (y < 0 || y >= next.height || y + dy < 0 || y + dy >= prev.height) {
        return 255.0;
    }
    // prev row y+dy against next row y: the same pairing the score uses.
    const quint8* rp = prev.row(y + dy);
    const quint8* rn = next.row(y);
    qint64 sum = 0;
    for (int c = 0; c < next.columns; ++c) {
        sum += qAbs(static_cast<int>(rp[c]) - static_cast<int>(rn[c]));
    }
    return qreal(sum) / next.columns;
}

OverlapVerdict rowVerdict(const RowSignature& prev,
                          const RowSignature& next,
                          int dy,
                          int ignoreTop,
                          int ignoreBottom,
                          qreal tolerance)
{
    OverlapVerdict verdict;
    const int height = next.height;
    const int yLo = qMax(ignoreTop, 0);
    const int yHi = qMin(height - ignoreBottom - dy, height - ignoreBottom);
    if (yHi <= yLo) {
        return verdict;
    }
    verdict.rows = yHi - yLo;
    int firstBad = -1;
    int lastBad = -1;
    for (int y = yLo; y < yHi; ++y) {
        if (rowMeanDifference(prev, next, y, dy) > tolerance) {
            if (firstBad < 0) {
                firstBad = y;
            }
            lastBad = y;
            ++verdict.bad;
        }
    }
    if (verdict.bad == 0) {
        // Nothing disagrees, so the whole overlap is "content": report its mean
        // difference, which is what a legible log needs.
        qreal sum = 0;
        for (int y = yLo; y < yHi; ++y) {
            sum += rowMeanDifference(prev, next, y, dy);
        }
        verdict.contentResidual = verdict.rows > 0 ? sum / verdict.rows : 255.0;
        return verdict;
    }
    for (int y = yLo; y <= lastBad; ++y) {
        if (rowMeanDifference(prev, next, y, dy) > tolerance) {
            ++verdict.leadingBad;
        } else {
            break;
        }
    }
    for (int y = yHi - 1; y >= firstBad; --y) {
        if (rowMeanDifference(prev, next, y, dy) > tolerance) {
            ++verdict.trailingBad;
        } else {
            break;
        }
    }
    const int insideLo = yLo + verdict.leadingBad;
    const int insideHi = yHi - verdict.trailingBad;
    if (insideHi > insideLo) {
        qreal sum = 0;
        for (int y = insideLo; y < insideHi; ++y) {
            sum += rowMeanDifference(prev, next, y, dy);
        }
        verdict.contentResidual = sum / (insideHi - insideLo);
    }
    return verdict;
}

// Turns the edge runs of a winning offset into the bands to skip, with the same
// two guards the fixed-bar detector needed: a band has to be big enough to be a
// bar rather than noise, and small enough that most of one step still gets
// appended.
FixedBands chromeBands(const Score& winner, int height, int dy)
{
    FixedBands bands;
    const int minimum = qMax(4, height / 100);
    const int cap = qMax(8, height / 8);
    if (winner.edgeTop >= minimum) {
        bands.top = qMin(winner.edgeTop, cap);
    }
    if (winner.edgeBottom >= minimum) {
        bands.bottom = qMin(winner.edgeBottom, cap);
    }
    bands.bottom = qMin(bands.bottom, dy / 2);
    return bands;
}

// Coarse-to-fine search. The coarse pass samples every third row and column and
// inspects every offset; the fine pass re-scores a few offsets around the best
// three at full sampling. Accuracy is unchanged (the exact offset is always
// re-scored), the cost is ~15x lower.
Score searchOffset(const RowSignature& prev,
                   const RowSignature& next,
                   const MatchParams& params,
                   int minOverlap)
{
    Score result;
    const int height = next.height;
    const int maxShift =
      params.maxShiftPx > 0
        ? qMin(params.maxShiftPx, height - minOverlap)
        : height - minOverlap;
    if (maxShift < 1) {
        return result;
    }

    QVector<QPair<qreal, int>> coarse;
    coarse.reserve(maxShift);
    for (int dy = 1; dy <= maxShift; dy += 2) {
        const qreal residual = scoreOffset(prev,
                                            next,
                                            dy,
                                            params.ignoreTop,
                                            params.ignoreBottom,
                                            3,
                                            3);
        coarse.append({ residual, dy });
    }
    std::sort(coarse.begin(),
              coarse.end(),
              [](const QPair<qreal, int>& l, const QPair<qreal, int>& r) {
                  return l.first < r.first;
              });

    const int candidates = qMin(3, coarse.size());
    qreal keeper = 255.0;
    int winner = 0;
    for (int i = 0; i < candidates; ++i) {
        const int center = coarse.at(i).second;
        for (int dy = qMax(1, center - 3); dy <= qMin(maxShift, center + 3);
             ++dy) {
            const qreal residual = scoreOffset(prev,
                                                next,
                                                dy,
                                                params.ignoreTop,
                                                params.ignoreBottom,
                                                1,
                                                1);
            if (residual < result.residual) {
                result.residual = residual;
                result.dy = dy;
                result.boundary = dy >= maxShift;
                winner = dy;
            }
        }
        // Keep the best coarse score outside the winner's neighbourhood: it is
        // the "some other alignment of these two frames" hypothesis.
        for (int j = 0; j < coarse.size(); ++j) {
            if (qAbs(coarse.at(j).second - center) > params.peakExclusionPx) {
                keeper = qMin(keeper, coarse.at(j).first);
                break;
            }
        }
    }
    // Recompute the runner-up from the *coarse* table around the winning offset.
    qreal runnerUp = 255.0;
    for (int j = 0; j < coarse.size(); ++j) {
        if (qAbs(coarse.at(j).second - result.dy) > params.peakExclusionPx) {
            runnerUp = qMin(runnerUp, coarse.at(j).first);
        }
    }
    result.runnerUp = qMin(runnerUp, keeper);
    if (winner > 0) {
        // Measured once, for the winner only: it is the expensive one (every row,
        // every sample) and it is the only verdict that matters.
        const OverlapVerdict verdict = rowVerdict(prev,
                                                  next,
                                                  winner,
                                                  params.ignoreTop,
                                                  params.ignoreBottom,
                                                  params.rowTolerance);
        result.rowMatchRatio = verdict.agreement();
        result.edgeTop = verdict.leadingBad;
        result.edgeBottom = verdict.trailingBad;
        result.contentResidual = verdict.contentResidual;
        result.edgesOnly = verdict.edgesOnly();
    }
    return result;
}

// Draws a deterministic fake page: headings, paragraphs of ragged text, image
// blocks and a footer rule. Same seed always produces the same page, so a failure
// in the self test can be reproduced exactly.
struct PageRng
{
    quint64 state;
    explicit PageRng(quint64 seed)
      : state(seed)
    {}
    quint32 next()
    {
        state += 0x9E3779B97F4A7C15ULL;
        quint64 z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return static_cast<quint32>(z ^ (z >> 31));
    }
    int range(int lo, int hi) { return lo + int(next() % quint32(hi - lo)); }
};

QImage makePage(int width,
                int height,
                quint64 seed,
                int headerPx = 0,
                int footerPx = 0,
                bool periodic = false)
{
    QImage page(width, height, QImage::Format_RGB32);
    page.fill(QColor(250, 250, 252));
    QPainter painter(&page);
    painter.setRenderHint(QPainter::Antialiasing, false);
    PageRng rng(seed);
    int y = headerPx;
    int block = 0;
    while (y < height - footerPx) {
        if (periodic) {
            // A tiled strip: identical every 120 rows. Nothing distinguishes one
            // period from the next, which is exactly the trap the matcher has to
            // reject unless something unique breaks the symmetry.
            for (int i = 0; i < 120 && y < height - footerPx; ++i, ++y) {
                const int x = 20 + (i * 37) % (width - 60);
                painter.fillRect(QRect(x, y, 180 + (i % 7) * 14, 4),
                                 QColor(40, 44, 52));
            }
            continue;
        }
        if (block % 5 == 0) {
            painter.fillRect(QRect(20, y, width - 40, 18), QColor(24, 28, 38));
            y += 30;
        } else if (block % 5 == 3) {
            painter.fillRect(QRect(20, y, width - 40, 160), QColor(70, 110, 160));
            painter.fillRect(QRect(30, y + 10, 120, 120), QColor(210, 220, 235));
            painter.fillRect(QRect(170, y + 10, 90, 120), QColor(120, 160, 90));
            y += 176;
        } else {
            const int paragraphs = rng.range(3, 6);
            for (int p = 0; p < paragraphs && y < height - footerPx; ++p) {
                int x = 20;
                const int words = rng.range(4, 9);
                for (int w = 0; w < words; ++w) {
                    const int wordWidth = rng.range(18, 70);
                    painter.fillRect(QRect(x, y, wordWidth, 9),
                                     QColor(60, 64, 72));
                    x += wordWidth + rng.range(6, 12);
                    if (x > width - 40) {
                        break;
                    }
                }
                y += 20;
            }
            y += 8;
        }
        ++block;
    }
    if (headerPx > 0) {
        painter.fillRect(QRect(0, 0, width, headerPx), QColor(32, 60, 96));
        painter.fillRect(QRect(12, headerPx / 2 - 4, 140, 8),
                         QColor(240, 244, 250));
    }
    if (footerPx > 0) {
        painter.fillRect(QRect(0, height - footerPx, width, footerPx),
                         QColor(40, 52, 44));
        painter.fillRect(QRect(width - 160, height - footerPx + 8, 140, 6),
                         QColor(220, 230, 220));
    }
    painter.end();
    return page;
}

// A page full of unrelated noise: two crops of it are not related by any shift,
// which is how a "different page / window moved" frame pair looks.
QImage makeNoise(int width, int height, quint64 seed)
{
    QImage image(width, height, QImage::Format_RGB32);
    PageRng rng(seed);
    for (int y = 0; y < height; ++y) {
        auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < width; ++x) {
            const quint8 v = static_cast<quint8>(rng.next() & 0xFF);
            line[x] = qRgb(v, v, v);
        }
    }
    return image;
}

} // namespace

QString MatchResult::statusName() const
{
    switch (status) {
        case Matched:
            return QStringLiteral("matched");
        case NoChange:
            return QStringLiteral("no-change");
        case Backward:
            return QStringLiteral("backward");
        case NoOverlap:
            return QStringLiteral("no-overlap");
        case NotConfident:
            return QStringLiteral("not-confident");
        case Invalid:
        default:
            return QStringLiteral("invalid");
    }
}

RowSignature buildSignature(const QImage& image, int columns)
{
    RowSignature signature;
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
        return signature;
    }
    signature.width = image.width();
    signature.height = image.height();
    signature.columns = qBound(1, columns, image.width());
    signature.data.resize(qsizetype(signature.height) * signature.columns);
    const QImage source =
      image.format() == QImage::Format_RGB32 || image.format() == QImage::Format_ARGB32 ||
          image.format() == QImage::Format_ARGB32_Premultiplied
        ? image
        : image.convertToFormat(QImage::Format_RGB32);
    for (int y = 0; y < signature.height; ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(source.constScanLine(y));
        quint8* out = signature.data.data() + qsizetype(y) * signature.columns;
        for (int c = 0; c < signature.columns; ++c) {
            const int x = signature.columns == 1
                            ? 0
                            : (c * (signature.width - 1)) / (signature.columns - 1);
            out[c] = grayOf(line[x]);
        }
    }
    return signature;
}

qreal signatureDifference(const RowSignature& a,
                          const RowSignature& b,
                          int dy,
                          int rowStride,
                          int columnStride)
{
    if (!a.isValid() || !b.isValid() || a.columns != b.columns) {
        return 255.0;
    }
    qint64 sum = 0;
    qint64 count = 0;
    for (int y = 0; y < b.height; y += qMax(1, rowStride)) {
        const int ay = y + dy;
        if (ay < 0 || ay >= a.height) {
            continue;
        }
        const quint8* ra = a.row(ay);
        const quint8* rb = b.row(y);
        for (int c = 0; c < b.columns; c += qMax(1, columnStride)) {
            sum += qAbs(static_cast<int>(ra[c]) - static_cast<int>(rb[c]));
            ++count;
        }
    }
    return count > 0 ? qreal(sum) / count : 255.0;
}

MatchResult matchVertical(const QImage& previous,
                          const QImage& next,
                          const MatchParams& params)
{
    MatchResult result;
    if (previous.isNull() || next.isNull()) {
        result.detail = QStringLiteral("empty frame");
        return result;
    }
    if (previous.size() != next.size()) {
        result.detail = QStringLiteral("frame size changed (%1x%2 -> %3x%4)")
                          .arg(previous.width())
                          .arg(previous.height())
                          .arg(next.width())
                          .arg(next.height());
        return result;
    }
    const int height = next.height();
    if (next.width() < 8 || height < 16) {
        result.detail = QStringLiteral("frame too small to match");
        return result;
    }

    const RowSignature prev = buildSignature(previous, params.columns);
    const RowSignature now = buildSignature(next, params.columns);
    if (!prev.isValid() || !now.isValid()) {
        result.detail = QStringLiteral("could not build signatures");
        return result;
    }

    const qreal identical = signatureDifference(prev, now, 0);
    const int minOverlap = qMax(params.minOverlapPx,
                                qRound(height * params.minOverlapRatio));

    // Frozen frame: nothing moved, nothing to append. Checked first so that a
    // static picture is never reported as a tiny scroll.
    if (identical <= params.identicalTolerance) {
        result.status = MatchResult::NoChange;
        result.residual = identical;
        result.detail = QStringLiteral("frames identical (diff %1)")
                          .arg(identical, 0, 'f', 2);
        return result;
    }

    const Score forward = searchOffset(prev, now, params, minOverlap);
    const int maxShift = params.maxShiftPx > 0
                           ? qMin(params.maxShiftPx, height - minOverlap)
                           : height - minOverlap;
    result.dy = forward.dy;
    result.residual = forward.residual;
    result.confidence = forward.residual > 0.001
                          ? forward.runnerUp / forward.residual
                          : 999.0;
    result.overlap = forward.dy > 0 ? height - forward.dy : 0;

    const bool atSearchEdge = forward.dy >= maxShift - 1;
    if (atSearchEdge && forward.residual > params.maxResidual) {
        // Every offset the caller allowed still leaves a mismatch, and the best
        // one is the largest allowed: the content moved further than the region
        // can bridge. Reported separately from "not confident" because the user
        // can fix this by scrolling less.
        result.status = MatchResult::NoOverlap;
        result.detail =
          QStringLiteral("no candidate inside %1 rows scored below %2 "
                         "(best %3 at %4)")
            .arg(maxShift)
            .arg(params.maxResidual, 0, 'f', 1)
            .arg(forward.residual, 0, 'f', 1)
            .arg(forward.dy);
        return result;
    }

    const bool residualOk = forward.residual <= params.maxResidual;
    // Inside the content the pixels must be *exactly* the same at the right
    // offset, so this is a much tighter test than the overall residual - and it is
    // what keeps a coincidental edge alignment of two unrelated frames out.
    const bool chromeResidualOk =
      forward.contentResidual <= params.chromeResidualLimit;
    const bool strong = (residualOk || (forward.edgesOnly && chromeResidualOk)) &&
                        result.confidence >= params.minConfidence && forward.dy > 0;
    const bool agreeEnough = forward.rowMatchRatio >= params.minRowMatchRatio;
    // Chrome at the very top/bottom of the captured region disagrees by
    // definition, because it does not scroll. Accepting it as chrome is what lets
    // a chat window with an input box - or a browser with a toolbar - be captured
    // at all; dropping those rows from the append is what stops the bar from
    // appearing at every seam.
    const bool chromeOnly = forward.edgesOnly && chromeResidualOk &&
                            forward.rowMatchRatio >= params.minRowMatchRatioWithChrome;
    if (strong && (agreeEnough || chromeOnly)) {
        result.status = MatchResult::Matched;
        result.rowMatchRatio = forward.rowMatchRatio;
        result.contentResidual = forward.contentResidual;
        result.fixedBands = chromeBands(forward, height, forward.dy);
        result.detail = QStringLiteral("dy=%1 overlap=%2 residual=%3 "
                                       "rows=%4 confidence=%5%6")
                          .arg(forward.dy)
                          .arg(result.overlap)
                          .arg(forward.residual, 0, 'f', 2)
                          .arg(forward.rowMatchRatio, 0, 'f', 3)
                          .arg(result.confidence, 0, 'f', 2)
                          .arg(chromeOnly
                                 ? QStringLiteral(" chrome=%1/%2")
                                     .arg(result.fixedBands.top)
                                     .arg(result.fixedBands.bottom)
                                 : QString());
        return result;
    }

    // Not a forward scroll: ask the opposite question before giving up. If the
    // previous frame sits *lower* in the new one, the user scrolled up, and
    // appending would duplicate a block instead of extending the picture.
    const Score backward = searchOffset(now, prev, params, minOverlap);
    const qreal backwardConfidence =
      backward.residual > 0.001 ? backward.runnerUp / backward.residual : 999.0;
    if (backward.dy > 0 && backward.residual <= params.maxResidual &&
        backwardConfidence >= params.minConfidence &&
        backward.rowMatchRatio >= params.minRowMatchRatio) {
        result.status = MatchResult::Backward;
        result.dy = -backward.dy;
        result.overlap = height - backward.dy;
        result.residual = backward.residual;
        result.confidence = backwardConfidence;
        result.detail = QStringLiteral("content moved down by %1")
                          .arg(backward.dy);
        return result;
    }

    result.status = MatchResult::NotConfident;
    result.rowMatchRatio = forward.rowMatchRatio;
    result.detail =
      QStringLiteral("best dy=%1 residual=%2 (limit %3) rows=%4 (needs %5) "
                     "confidence=%6 (needs %7)")
        .arg(forward.dy)
        .arg(forward.residual, 0, 'f', 2)
        .arg(params.maxResidual, 0, 'f', 1)
        .arg(forward.rowMatchRatio, 0, 'f', 3)
        .arg(params.minRowMatchRatio, 0, 'f', 2)
        .arg(result.confidence, 0, 'f', 2)
        .arg(params.minConfidence, 0, 'f', 2);
    return result;
}

qreal frameDifference(const QImage& a, const QImage& b, int sampleStride)
{
    if (a.isNull() || b.isNull() || a.size() != b.size()) {
        return 255.0;
    }
    const int stride = qMax(1, sampleStride);
    const QImage left = a.format() == QImage::Format_RGB32
                          ? a
                          : a.convertToFormat(QImage::Format_RGB32);
    const QImage right = b.format() == QImage::Format_RGB32
                           ? b
                           : b.convertToFormat(QImage::Format_RGB32);
    qint64 sum = 0;
    qint64 count = 0;
    for (int y = 0; y < left.height(); y += stride) {
        const auto* la = reinterpret_cast<const QRgb*>(left.constScanLine(y));
        const auto* lb = reinterpret_cast<const QRgb*>(right.constScanLine(y));
        for (int x = 0; x < left.width(); x += stride) {
            sum += qAbs(grayOf(la[x]) - grayOf(lb[x]));
            ++count;
        }
    }
    return count > 0 ? qreal(sum) / count : 255.0;
}

int scrollMatcherSelfTest(QStringList* report)
{
    int failures = 0;
    auto check = [&](const QString& name, bool ok, const QString& detail) {
        if (report != nullptr) {
            report->append(QStringLiteral("%1 %2 : %3")
                             .arg(ok ? QStringLiteral("OK  ")
                                     : QStringLiteral("FAIL"))
                             .arg(name, detail));
        }
        if (!ok) {
            ++failures;
        }
    };

    const int W = 640;
    const int H = 600;
    const QImage page = makePage(W, 4200, 20261211);

    // 1. Plain scrolling: the offset must come back exactly, not approximately.
    for (const int dy : { 137, 340, 480 }) {
        const QImage previous = page.copy(0, 1000, W, H);
        const QImage next = page.copy(0, 1000 + dy, W, H);
        const MatchResult result = matchVertical(previous, next);
        check(QStringLiteral("plain scroll dy=%1").arg(dy),
              result.matched() && result.dy == dy,
              result.detail);
    }

    // 2. A three-row scroll still has to be recognised (and be appended as three
    //    rows, not as a whole frame).
    {
        const QImage previous = page.copy(0, 1500, W, H);
        const QImage next = page.copy(0, 1503, W, H);
        const MatchResult result = matchVertical(previous, next);
        check(QStringLiteral("tiny scroll dy=3"),
              result.matched() && result.dy == 3,
              result.detail);
    }

    // 3. Frozen frame: no append, and specifically not a bogus 1-row scroll.
    {
        const QImage previous = page.copy(0, 2000, W, H);
        const MatchResult result = matchVertical(previous, previous);
        check(QStringLiteral("frozen frame -> no-change"),
              result.status == MatchResult::NoChange,
              result.detail);
    }

    // 4. Blank region (white page, caret-free): nothing to append either.
    {
        QImage blank(W, H, QImage::Format_RGB32);
        blank.fill(Qt::white);
        const MatchResult result = matchVertical(blank, blank);
        check(QStringLiteral("blank region -> no-change"),
              result.status == MatchResult::NoChange,
              result.detail);
    }

    // 5. Step larger than the region: the overlap is too small to trust. It must
    //    say so instead of inventing a seam.
    {
        const QImage previous = page.copy(0, 1000, W, H);
        const QImage next = page.copy(0, 1000 + H - 6, W, H);
        const MatchResult result = matchVertical(previous, next);
        check(QStringLiteral("step with 6px overlap -> refused"),
              !result.matched(),
              QStringLiteral("%1 (%2)").arg(result.statusName(), result.detail));
    }

    // 5b. A step that leaves no overlap at all is not a match by any measure,
    //     however plausible an alignment of the repeated paragraphs looks.
    {
        const QImage previous = page.copy(0, 1000, W, H);
        const QImage next = page.copy(0, 1000 + H + 120, W, H);
        const MatchResult result = matchVertical(previous, next);
        check(QStringLiteral("step past the region -> refused"),
              !result.matched(),
              QStringLiteral("%1 (%2)").arg(result.statusName(), result.detail));
    }

    // 6. Two unrelated frames (window replaced, page switched) are never stitched.
    {
        const QImage previous = makeNoise(W, H, 11);
        const QImage next = makeNoise(W, H, 12);
        const MatchResult result = matchVertical(previous, next);
        check(QStringLiteral("unrelated frames -> refused"),
              !result.matched(),
              QStringLiteral("%1 (%2)").arg(result.statusName(), result.detail));
    }

    // 7. Reverse scrolling is recognised as such, so the caller can refuse to
    //    append a duplicated block and tell the user to scroll down again.
    {
        const QImage previous = page.copy(0, 1800, W, H);
        const QImage next = page.copy(0, 1800 - 220, W, H);
        const MatchResult result = matchVertical(previous, next);
        check(QStringLiteral("reverse scroll -> backward"),
              result.status == MatchResult::Backward && result.dy == -220,
              QStringLiteral("%1 (%2)").arg(result.statusName(), result.detail));
    }

    // 8. Repeated texture without any unique landmark: several offsets fit
    //    equally well, so the honest answer is "cannot tell", not a guess.
    {
        const QImage tiled = makePage(W, 3000, 7, 0, 0, true);
        const QImage previous = tiled.copy(0, 1000, W, H);
        const QImage next = tiled.copy(0, 1000 + 240, W, H);
        const MatchResult result = matchVertical(previous, next);
        check(QStringLiteral("periodic texture -> refused or exact"),
              !result.matched() || (result.dy % 120) == 0,
              QStringLiteral("%1 dy=%2 (%3)")
                .arg(result.statusName())
                .arg(result.dy)
                .arg(result.detail));
    }

    // 8b. A big uniform area is not a bar. This is the case the desktop run hit:
    //     the page started with blank margin and ended with blank space, both
    //     "identical at the same screen position", and the first version called
    //     them chrome and dropped 238 rows at every seam.
    {
        QImage previous = page.copy(0, 900, W, H);
        QImage next = page.copy(0, 1200, W, H);
        for (QImage* frame : { &previous, &next }) {
            QPainter painter(frame);
            painter.fillRect(QRect(0, 0, W, H / 3), QColor(250, 250, 250));
            painter.fillRect(QRect(0, H - H / 4, W, H / 4), QColor(250, 250, 250));
            painter.end();
        }
        const MatchResult result = matchVertical(previous, next);
        // The dangerous half is the bottom: those rows are dropped from every
        // append, so a false bottom band deletes content. A top band only trims
        // what the matcher compares, which is why it is allowed here.
        check(QStringLiteral("uniform margins never drop content"),
              result.matched() && result.fixedBands.bottom == 0,
              QStringLiteral("%1 top=%2 bottom=%3")
                .arg(result.statusName())
                .arg(result.fixedBands.top)
                .arg(result.fixedBands.bottom));
    }

    // 9. Fixed header/footer: a browser toolbar above, an input box below. Both
    //    are painted at the same screen position in every frame, independent of
    //    the content that scrolls underneath - which is exactly why they must not
    //    be appended at every seam, and how they are recognised.
    {
        QImage previous = page.copy(0, 900, W, H);
        QImage next = page.copy(0, 1200, W, H);
        const int stickyTop = 72;
        const int stickyBottom = 54;
        for (QImage* frame : { &previous, &next }) {
            QPainter painter(frame);
            painter.fillRect(QRect(0, 0, W, stickyTop), QColor(32, 60, 96));
            painter.fillRect(QRect(12, stickyTop / 2 - 4, 140, 8), Qt::white);
            painter.fillRect(
              QRect(0, H - stickyBottom, W, stickyBottom), QColor(52, 52, 58));
            painter.fillRect(QRect(20, H - stickyBottom + 16, W - 40, 22),
                             Qt::white);
            painter.end();
        }
        // Nothing declared: the matcher has to find the offset *and* the bars on
        // its own, from the same pair. This is the case that used to be refused
        // outright once the bar was more than a tenth of the window.
        const MatchResult blind = matchVertical(previous, next);
        check(QStringLiteral("sticky bars: matched blind"),
              blind.matched() && blind.dy == 300,
              blind.detail);
        check(QStringLiteral("sticky bars: reported with the match"),
              qAbs(blind.fixedBands.top - stickyTop) <= 6 &&
                qAbs(blind.fixedBands.bottom - stickyBottom) <= 6,
              QStringLiteral("top=%1 bottom=%2")
                .arg(blind.fixedBands.top)
                .arg(blind.fixedBands.bottom));

        // ... and with the bars declared, the matcher still finds the real
        // offset instead of locking onto them.
        MatchParams ignore;
        ignore.ignoreTop = blind.fixedBands.top;
        ignore.ignoreBottom = blind.fixedBands.bottom;
        const MatchResult result = matchVertical(previous, next, ignore);
        check(QStringLiteral("match with sticky bars declared"),
              result.matched() && result.dy == 300,
              result.detail);
        // With the bars excluded the matcher only sees content, so it reports no
        // bands of its own - which is right: the caller already knows them. What
        // matters is that the match is now clean instead of marginal.
        check(QStringLiteral("declared bands give a clean match"),
              result.matched() && result.dy == 300 &&
                result.rowMatchRatio > 0.99 && result.residual < 5.0,
              QStringLiteral("rows=%1 residual=%2 (blind: rows=%3 residual=%4)")
                .arg(result.rowMatchRatio, 0, 'f', 3)
                .arg(result.residual, 0, 'f', 2)
                .arg(blind.rowMatchRatio, 0, 'f', 3)
                .arg(blind.residual, 0, 'f', 2));
    }

    // 10. What the capture loop asks every tick: "has the picture stopped
    //     moving?" - identical frames are quiet, a scrolled one is not.
    {
        const QImage a = page.copy(0, 1200, W, H);
        const QImage b = page.copy(0, 1200, W, H);
        const QImage c = page.copy(0, 1240, W, H);
        check(QStringLiteral("stability: same frame"),
              frameDifference(a, b) < 0.5,
              QString::number(frameDifference(a, b)));
        check(QStringLiteral("stability: moved frame"),
              frameDifference(a, c) > 2.0,
              QString::number(frameDifference(a, c)));
    }

    // 11. A blinking caret inside an otherwise still frame must not block
    //     stability forever (it changes a handful of pixels).
    {
        QImage a = page.copy(0, 1200, W, H);
        QImage b = a;
        QPainter painter(&b);
        painter.fillRect(QRect(300, 280, 2, 18), Qt::black);
        painter.end();
        check(QStringLiteral("stability: caret blink"),
              frameDifference(a, b) < 1.2,
              QString::number(frameDifference(a, b)));
    }

    return failures;
}

} // namespace scroll
