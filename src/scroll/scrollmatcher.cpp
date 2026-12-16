// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "scrollmatcher.h"

#include <QColor>
#include <QPainter>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <cstring>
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

// The x position of sample `c` in a row of `width` pixels. One implementation for
// every signature, so a strip copied into the picture's signature and a signature
// built from scratch describe the same columns.
inline int sampleX(int c, int columns, int width)
{
    if (columns <= 1) {
        return 0;
    }
    return (c * (width - 1)) / (columns - 1);
}

// Mean absolute difference between two sampled rows.
qreal rowPairDifference(const quint8* a, const quint8* b, int columns, int stride)
{
    qint64 sum = 0;
    int count = 0;
    for (int c = 0; c < columns; c += stride) {
        sum += qAbs(static_cast<int>(a[c]) - static_cast<int>(b[c]));
        ++count;
    }
    return count > 0 ? qreal(sum) / count : 255.0;
}

// How much detail a row carries: mean deviation from its own mean. A row of solid
// colour scores ~0 and cannot tell one offset from another, which is why probe rows
// are picked by this number instead of by position.
qreal rowStructure(const quint8* row, int columns)
{
    qint64 sum = 0;
    for (int c = 0; c < columns; ++c) {
        sum += row[c];
    }
    const qreal mean = qreal(sum) / columns;
    qint64 deviation = 0;
    for (int c = 0; c < columns; ++c) {
        deviation += qAbs(qreal(row[c]) - mean);
    }
    return qreal(deviation) / columns;
}

// Where the disagreement sits, not just how much of it there is.
//
// The rows of a frame compared with the rows of the picture at a candidate anchor
// fall into three groups: those that agree, those that disagree in a run touching
// the top or bottom of the overlap, and those that disagree in the middle. The
// middle is the discriminating part: a page full of fixed chrome (a browser
// toolbar, a chat input box) disagrees only at the edges, while a wrong anchor - or
// two different pages - disagrees somewhere in the middle too.
struct OverlapVerdict
{
    int rows{ 0 };
    int bad{ 0 };
    int leadingBad{ 0 };
    int trailingBad{ 0 };
    qreal residual{ 255.0 };
    qreal contentResidual{ 255.0 };
    // Robust evidence: only rows with structure >= structureFloor count, and the
    // worst maxOutlierRatio share of those may be ignored (hover highlight,
    // tooltip, caret, animation). See MatchParams.
    int informative{ 0 };
    int informativeGood{ 0 };
    qreal robustResidual{ 255.0 };
    int informativeThirds{ 0 };
    int inlierThirds{ 0 };

    qreal agreement() const { return rows > 0 ? qreal(rows - bad) / rows : 0.0; }
    qreal informativeAgreement() const
    {
        return informative > 0 ? qreal(informativeGood) / informative : 0.0;
    }
    bool edgesOnly() const { return bad > 0 && bad <= leadingBad + trailingBad; }
};

// Compares frame rows [yLo, yHi) against picture rows (anchor + y).
OverlapVerdict compareOverlap(const RowSignature& frame,
                              const RowSignature& picture,
                              const QVector<quint8>& informative,
                              const MatchParams& params,
                              int yLo,
                              int yHi,
                              int anchor)
{
    OverlapVerdict verdict;
    if (yHi <= yLo) {
        return verdict;
    }
    const qreal tolerance = params.rowTolerance;
    verdict.rows = yHi - yLo;
    QVector<qreal> differences(verdict.rows);
    QVector<qreal> informativeDiffs;
    informativeDiffs.reserve(verdict.rows);
    bool thirdHasInfo[3] = { false, false, false };
    bool thirdHasInlier[3] = { false, false, false };
    qint64 sum = 0;
    int firstBad = -1;
    int lastBad = -1;
    for (int i = 0; i < verdict.rows; ++i) {
        const int y = yLo + i;
        const qreal difference =
          rowPairDifference(frame.row(y), picture.row(anchor + y), frame.columns, 1);
        differences[i] = difference;
        sum += difference;
        const bool good = difference <= tolerance;
        if (!good) {
            if (firstBad < 0) {
                firstBad = i;
            }
            lastBad = i;
            ++verdict.bad;
        }
        if (y < informative.size() && informative.at(y)) {
            ++verdict.informative;
            informativeDiffs.append(difference);
            const int third = qMin(2, (i * 3) / verdict.rows);
            thirdHasInfo[third] = true;
            if (good) {
                ++verdict.informativeGood;
                thirdHasInlier[third] = true;
            }
        }
    }
    verdict.residual = qreal(sum) / verdict.rows;
    for (int t = 0; t < 3; ++t) {
        if (thirdHasInfo[t]) {
            ++verdict.informativeThirds;
        }
        if (thirdHasInlier[t]) {
            ++verdict.inlierThirds;
        }
    }
    if (verdict.informative > 0) {
        const int count = int(informativeDiffs.size());
        const int keep = qBound(1, int(std::llround(count * (1.0 - params.maxOutlierRatio))), count);
        if (keep < count) {
            std::nth_element(informativeDiffs.begin(),
                             informativeDiffs.begin() + keep,
                             informativeDiffs.end());
        }
        qreal robustSum = 0;
        for (int i = 0; i < keep; ++i) {
            robustSum += informativeDiffs.at(i);
        }
        verdict.robustResidual = robustSum / keep;
    }
    if (verdict.bad == 0) {
        verdict.contentResidual = verdict.residual;
        return verdict;
    }
    for (int i = 0; i <= lastBad; ++i) {
        if (differences[i] > tolerance) {
            ++verdict.leadingBad;
        } else {
            break;
        }
    }
    for (int i = verdict.rows - 1; i >= firstBad; --i) {
        if (differences[i] > tolerance) {
            ++verdict.trailingBad;
        } else {
            break;
        }
    }
    const int insideLo = verdict.leadingBad;
    const int insideHi = verdict.rows - verdict.trailingBad;
    if (insideHi > insideLo) {
        qreal inside = 0;
        for (int i = insideLo; i < insideHi; ++i) {
            inside += differences[i];
        }
        verdict.contentResidual = inside / (insideHi - insideLo);
    }
    return verdict;
}

// A candidate anchor: how many probe rows found it, how well they agree with the
// picture there, and how many probe rows could have been checked from there.
struct Seed
{
    int anchor{ 0 };
    int hits{ 0 };
    qreal cost{ 0.0 };
    int expected{ 0 };

    // Lower is better: the mean agreement of the probes that found this anchor, plus
    // a penalty for every probe that should have been visible there and was not. The
    // "should have been" part matters at the ends of the picture, where only half the
    // frame overlaps: without it an anchor in the middle of a long picture always
    // beats the correct one near its edge.
    //
    // Counting hits alone is not enough either: a probe row inside a vertically
    // uniform block matches a hundred places at zero cost and would bury the real
    // anchor under its own certainty.
    qreal rank() const
    {
        if (hits <= 0) {
            return 999.0;
        }
        return cost / hits + 4.0 * qMax(0, expected - hits);
    }
};

// Keeps the `capacity` best seeds seen so far, cheapest possible: the tail is
// compared before anything moves, so the flood of candidate anchors a blank page
// produces costs one real compare each.
void offerSeed(QVector<Seed>* seeds, int capacity, const Seed& seed)
{
    const qreal rank = seed.rank();
    if (seeds->size() >= capacity && rank >= seeds->last().rank()) {
        return;
    }
    int at = seeds->size();
    while (at > 0 && seeds->at(at - 1).rank() > rank) {
        --at;
    }
    seeds->insert(at, seed);
    if (seeds->size() > capacity) {
        seeds->removeLast();
    }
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

// Simulates a :hover / selection highlight sitting on a fixed screen band while
// the page scrolls underneath: the tint is blended over whatever happens to be
// there in each grab, so the same content row is tinted in one frame and clean in
// the next (the text stays readable, so those rows remain structured - this is a
// colour change, not a missing block).
QImage tintedBand(const QImage& frame,
                  int yLo,
                  int yHi,
                  const QColor& tint,
                  int alpha)
{
    QImage out = frame.convertToFormat(QImage::Format_RGB32);
    QPainter painter(&out);
    painter.fillRect(QRect(0, yLo, out.width(), qMax(0, yHi - yLo)),
                     QColor(tint.red(), tint.green(), tint.blue(), alpha));
    painter.end();
    return out;
}

// Grows a picture the way the session's canvas does: new rows at the bottom.
QImage appendRows(const QImage& picture, const QImage& rows)
{
    if (picture.isNull() || rows.isNull() || rows.width() != picture.width()) {
        return picture;
    }
    QImage grown(picture.width(), picture.height() + rows.height(),
                 QImage::Format_RGB32);
    const int bytes = picture.width() * 4;
    for (int y = 0; y < picture.height(); ++y) {
        std::memcpy(grown.scanLine(y), picture.constScanLine(y), bytes);
    }
    for (int y = 0; y < rows.height(); ++y) {
        std::memcpy(grown.scanLine(picture.height() + y), rows.constScanLine(y),
                    bytes);
    }
    return grown;
}

} // namespace

QString CanvasMatchResult::statusName() const
{
    switch (status) {
        case Matched:
            return QStringLiteral("matched");
        case NoChange:
            return QStringLiteral("no-change");
        case CannotPlace:
            return QStringLiteral("cannot-place");
        case NoStructure:
            return QStringLiteral("no-structure");
        case Invalid:
        default:
            return QStringLiteral("invalid");
    }
}

// ---------------------------------------------------------------------------
// Signatures
// ---------------------------------------------------------------------------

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
      image.format() == QImage::Format_RGB32 ? image
                                             : image.convertToFormat(QImage::Format_RGB32);
    for (int y = 0; y < signature.height; ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(source.constScanLine(y));
        quint8* out = signature.data.data() + qsizetype(y) * signature.columns;
        for (int c = 0; c < signature.columns; ++c) {
            out[c] = grayOf(line[sampleX(c, signature.columns, signature.width)]);
        }
    }
    return signature;
}

void sampleRowSignature(const QImage& image, int y, int columns, quint8* out)
{
    if (image.isNull() || y < 0 || y >= image.height() || columns <= 0 || out == nullptr) {
        return;
    }
    const QImage source =
      image.format() == QImage::Format_RGB32 ? image
                                             : image.convertToFormat(QImage::Format_RGB32);
    const auto* line = reinterpret_cast<const QRgb*>(source.constScanLine(y));
    for (int c = 0; c < columns; ++c) {
        out[c] = grayOf(line[sampleX(c, columns, source.width())]);
    }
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

// ---------------------------------------------------------------------------
// Placement arithmetic
// ---------------------------------------------------------------------------

PlaceResult placeFrame(int anchor,
                       int frameHeight,
                       int canvasRows,
                       int topBand,
                       int bottomBand)
{
    PlaceResult place;
    const int contentTop = qBound(0, topBand, frameHeight / 2);
    const int contentBottom = frameHeight - qBound(0, bottomBand, frameHeight / 2);
    const int contentRows = contentBottom - contentTop;
    if (contentRows <= 0) {
        return place;
    }
    const int pictureTop = anchor + contentTop;
    const int pictureBottom = anchor + contentBottom;
    if (pictureTop < 0) {
        // The frame shows rows above the top of the picture: prepend them.
        place.prependFrom = contentTop;
        place.prependRows = qMin(-pictureTop, contentRows);
    }
    if (pictureBottom > canvasRows) {
        // ... and rows below the bottom: append them. Both can only happen for a
        // frame taller than the picture, which is the very first step.
        const int room = contentRows - place.prependRows;
        place.appendRows = qMin(pictureBottom - canvasRows, room);
        place.appendFrom = contentBottom - place.appendRows;
    }
    return place;
}

// ---------------------------------------------------------------------------
// Placement
// ---------------------------------------------------------------------------

CanvasMatchResult matchFrameToCanvas(const QImage& frame,
                                     const RowSignature& picture,
                                     const MatchParams& params,
                                     int hintAnchor,
                                     int hintRadius)
{
    CanvasMatchResult result;
    if (frame.isNull() || !picture.isValid()) {
        result.detail = QStringLiteral("empty frame or empty picture");
        return result;
    }
    if (picture.external == nullptr && picture.data.isEmpty()) {
        result.detail = QStringLiteral("picture signature has no rows");
        return result;
    }
    const int columns = picture.columns;
    const RowSignature signature = buildSignature(frame, columns);
    if (!signature.isValid() || signature.columns != columns) {
        result.detail = QStringLiteral("could not sample the frame (%1 columns)")
                          .arg(columns);
        return result;
    }
    const int H = signature.height;
    const int N = picture.height;
    if (H < 16 || N < 16) {
        result.detail = QStringLiteral("frame %1 rows, picture %2 rows: too small")
                          .arg(H)
                          .arg(N);
        return result;
    }

    const int top = qBound(0, params.ignoreTop, H / 2);
    const int bottom = qBound(0, params.ignoreBottom, H / 2);
    const int contentRows = H - top - bottom;
    if (contentRows < 16) {
        result.detail = QStringLiteral("the declared bands leave no content rows");
        return result;
    }
    const int minOverlap =
      qMax(params.minOverlapPx, qRound(contentRows * params.minOverlapRatio));

    // Probe rows, one per horizontal band of the frame. Bands rather than "the six
    // most detailed rows anywhere": the overlap between a frame and the picture is
    // usually a slice at one end - the top when scrolling down, the bottom when
    // scrolling up - so a probe set drawn only from the middle would leave the very
    // place the frame can be recognised by uncovered. Within its band each probe is
    // the row with the most structure: a row of solid colour matches every row of a
    // blank page equally well and would bury the real answer in noise.
    // Evidence rows, once for every row: horizontal detail AND a real vertical
    // difference from a neighbour. A plate of solid colour (blank margin, a flat
    // image band) can be horizontally detailed yet identical for dozens of rows,
    // and would otherwise match every nearby offset at zero cost - enough to pad a
    // trimmed score or tie the true anchor with a bogus one. Blank rows and flat
    // runs cannot say *where* a frame sits, so they neither vote nor count as
    // outliers; text, edges, photos and hover-tinted rows keep both properties.
    QVector<quint8> informative(H, 0);
    for (int y = 0; y < H; ++y) {
        if (rowStructure(signature.row(y), columns) < params.structureFloor) {
            continue;
        }
        qreal vertical = 0;
        if (y > 0) {
            vertical =
              rowPairDifference(signature.row(y), signature.row(y - 1), columns, 1);
        }
        if (y + 1 < H) {
            vertical = qMax(vertical, rowPairDifference(signature.row(y),
                                                        signature.row(y + 1), columns,
                                                        1));
        }
        if (vertical >= params.verticalFloor) {
            informative[y] = 1;
        }
    }
    QVector<int> probes;
    {
        constexpr int kBands = 12;
        const int step = qMax(1, contentRows / kBands);
        for (int i = 0; i < kBands; ++i) {
            const int lo = top + i * step;
            const int hi = i == kBands - 1 ? (H - bottom)
                                           : qMin(H - bottom, lo + step);
            int bestRow = -1;
            qreal bestStructure = 0;
            for (int y = lo; y < hi; ++y) {
                if (!informative.at(y)) {
                    continue;
                }
                const qreal structure =
                  rowStructure(signature.row(y), columns);
                if (structure > bestStructure) {
                    bestStructure = structure;
                    bestRow = y;
                }
            }
            if (bestRow >= 0) {
                probes.append(bestRow);
            }
        }
    }
    if (probes.isEmpty()) {
        result.status = CanvasMatchResult::NoStructure;
        result.detail = QStringLiteral("the frame has no recognisable detail "
                                       "(uniform colour), so its position cannot "
                                       "be decided");
        return result;
    }

    // Anchors at which at least `minOverlap` content rows overlap the picture.
    const int anchorLo = minOverlap - contentRows - top;
    const int anchorHi = N - minOverlap - top;
    if (anchorHi < anchorLo) {
        result.status = CanvasMatchResult::CannotPlace;
        result.detail = QStringLiteral("the picture (%1 rows) is shorter than the "
                                       "minimum overlap (%2 rows)")
                          .arg(N)
                          .arg(minOverlap);
        return result;
    }

    // Robust mean over the overlap's informative rows, each row's difference
    // capped at outlierCap. Blank rows and flat runs prove nothing (a wrong offset
    // that hits a flat block must not score well), while a capped outlier still
    // costs something: a bogus anchor matching half the rows by coincidence can
    // never tie a true match, and one hover band cannot outweigh everything else.
    auto mediumScore = [&](int anchor) {
        const int lo = qMax(top, -anchor);
        const int hi = qMin(H - bottom, N - anchor);
        if (hi - lo < minOverlap) {
            return 255.0;
        }
        qreal sum = 0;
        int count = 0;
        for (int y = lo; y < hi; ++y) {
            if (!informative.at(y)) {
                continue;
            }
            const qreal diff = rowPairDifference(signature.row(y),
                                                 picture.row(anchor + y), columns, 2);
            sum += qMin(diff, params.outlierCap);
            ++count;
        }
        return count > 0 ? sum / count : 255.0;
    };

    // Candidate anchors, ranked by how well *all* the probes that can apply agree
    // with them.
    //
    // Counting single-probe hits is not enough: a probe row that sits inside a
    // vertically uniform block matches a hundred positions at zero cost and buries
    // the real anchor under its own certainty. What separates the true anchor is a
    // probe that *only* matches there - so every anchor keeps the mean cost of the
    // probes that found it, and anchors that more probes agree with are pushed to
    // the front.
    auto candidates = [&](int lo, int hi) {
        QVector<Seed> seeds;
        const int range = hi - lo + 1;
        if (range <= 0) {
            return seeds;
        }
        QVector<qreal> sums(range, 0.0);
        QVector<quint8> counts(range, 0);
        QVector<quint8> expected(range, 0);
        for (int probe : probes) {
            const quint8* probeRow = signature.row(probe);
            const int first = qMax(0, lo + probe);
            const int last = qMin(N - 1, hi + probe);
            for (int r = first; r <= last; ++r) {
                const int index = r - probe - lo;
                ++expected[index];
                const qreal cost =
                  rowPairDifference(probeRow, picture.row(r), columns, 2);
                if (cost > params.probeTolerance) {
                    continue; // this row did not come from here
                }
                sums[index] += cost;
                ++counts[index];
            }
        }
        seeds.reserve(32);
        for (int i = 0; i < range; ++i) {
            if (counts[i] == 0) {
                continue;
            }
            Seed seed;
            seed.anchor = lo + i;
            seed.hits = counts[i];
            seed.cost = sums[i];
            seed.expected = expected[i];
            offerSeed(&seeds, 32, seed);
        }
        return seeds;
    };

    // Try the neighbourhood of the last known position first: on a long picture
    // this is the difference between one millisecond and ten. The hint can only
    // cost time, never correctness - a miss falls through to the full search.
    int searchLo = anchorLo;
    int searchHi = anchorHi;
    if (hintRadius > 0) {
        searchLo = qMax(anchorLo, hintAnchor - hintRadius);
        searchHi = qMin(anchorHi, hintAnchor + hintRadius);
    }

    struct Attempt
    {
        bool placed{ false };
        int anchor{ 0 };
        OverlapVerdict verdict;
        qreal confidence{ 0 };
        qreal bestScore{ 255.0 };
        qreal runnerUp{ 255.0 };
    };

    auto attempt = [&](int lo, int hi) {
        Attempt best;
        if (hi < lo) {
            return best;
        }
        const QVector<Seed> seeds = candidates(lo, hi);
        if (seeds.isEmpty()) {
            return best;
        }
        // Seeds are single probes' best positions; merge the ones that describe the
        // same place (a probe row found a row or two apart) before scoring.
        QVector<Seed> clusters;
        for (const Seed& seed : seeds) {
            bool merged = false;
            for (Seed& cluster : clusters) {
                if (qAbs(cluster.anchor - seed.anchor) <= 5) {
                    cluster.hits += seed.hits;
                    cluster.cost += seed.cost;
                    merged = true;
                    break;
                }
            }
            if (!merged) {
                clusters.append(seed);
            }
            if (clusters.size() >= 10) {
                break;
            }
        }
        // Refine every cluster at full column sampling: the coarse pass looked at
        // every other column and can be a row off.
        QVector<QPair<int, qreal>> scored;
        constexpr qreal kScoreFloor = 0.25;
        for (const Seed& cluster : clusters) {
            for (int anchor = cluster.anchor - 5; anchor <= cluster.anchor + 5;
                 ++anchor) {
                if (anchor < lo || anchor > hi) {
                    continue;
                }
                const qreal score = mediumScore(anchor);
                if (score >= 255.0) {
                    continue;
                }
                scored.append({ anchor, score });
                if (score < best.bestScore) {
                    best.bestScore = score;
                    best.anchor = anchor;
                    best.placed = true;
                }
            }
        }
        if (!best.placed) {
            return best;
        }
        qreal runnerUp = 255.0;
        for (const QPair<int, qreal>& candidate : scored) {
            if (qAbs(candidate.first - best.anchor) > params.peakExclusionPx) {
                runnerUp = qMin(runnerUp, candidate.second);
            }
        }
        best.runnerUp = runnerUp;
        // Additive floor: two anchors that both score at the floor (two exact
        // alignments on a periodic page, or two equally good coincidences) yield a
        // ratio near one and are refused, instead of dividing zero by zero into
        // "infinitely confident".
        best.confidence =
          (runnerUp + kScoreFloor) / (best.bestScore + kScoreFloor);
        const int yLo = qMax(top, -best.anchor);
        const int yHi = qMin(H - bottom, N - best.anchor);
        best.verdict = compareOverlap(signature,
                                      picture,
                                      informative,
                                      params,
                                      yLo,
                                      yHi,
                                      best.anchor);
        return best;
    };

    // Strict path, unchanged: every overlapping row has to agree (with the
    // established edge-run relaxation for fixed bars).
    auto verdictExact = [&](const OverlapVerdict& verdict) {
        const bool residualOk = verdict.residual <= params.maxResidual;
        const bool chromeResidualOk = verdict.contentResidual <= params.chromeResidualLimit;
        const bool strong = residualOk || (verdict.edgesOnly() && chromeResidualOk);
        const bool agreeEnough = verdict.agreement() >= params.minRowMatchRatio;
        const bool chromeOnly = verdict.edgesOnly() && chromeResidualOk &&
                                verdict.agreement() >= params.minRowMatchRatioWithChrome;
        return strong && (agreeEnough || chromeOnly);
    };

    // Hover-tolerant path: a bounded minority of structured rows may disagree
    // (CSS :hover paint, a tooltip, an animation, or a highlight strip already
    // baked into the picture). The untouched rest still has to agree tightly,
    // across at least two thirds of the overlap - so this tolerates noise in a
    // few bands, not a rough or different page.
    auto verdictFuzzy = [&](const OverlapVerdict& verdict) {
        if (verdict.informative < params.minFuzzyRows) {
            return false;
        }
        if (verdict.informativeAgreement() < params.fuzzyMinInlierRatio) {
            return false;
        }
        if (verdict.robustResidual > params.fuzzyResidualLimit) {
            return false;
        }
        return verdict.inlierThirds >= qMin(2, verdict.informativeThirds);
    };

    // "Would this attempt be accepted?" - used only to decide whether the hinted
    // window was good enough, never to accept a frame.
    auto acceptable = [&](const Attempt& candidate) {
        if (!candidate.placed || candidate.confidence < params.minConfidence) {
            return false;
        }
        return verdictExact(candidate.verdict) || verdictFuzzy(candidate.verdict);
    };

    const bool narrowed = searchLo > anchorLo || searchHi < anchorHi;
    Attempt chosen = narrowed ? attempt(searchLo, searchHi) : Attempt{};
    if (!acceptable(chosen)) {
        // Either there was no hint or the hinted window found nothing worth
        // accepting: look at the whole picture before refusing the frame.
        const Attempt full = attempt(anchorLo, anchorHi);
        if (acceptable(full) || !chosen.placed) {
            chosen = full;
        }
    }

    result.anchor = chosen.anchor;
    result.overlap = chosen.verdict.rows;
    result.residual = chosen.verdict.residual;
    result.rowMatchRatio = chosen.verdict.agreement();
    result.contentResidual = chosen.verdict.contentResidual;
    result.confidence = chosen.confidence;
    result.edgeTop = chosen.verdict.leadingBad;
    result.edgeBottom = chosen.verdict.trailingBad;
    result.informativeRows = chosen.verdict.informative;
    result.inlierRatio = chosen.verdict.informativeAgreement();
    result.robustResidual = chosen.verdict.robustResidual;

    const bool exactOk = chosen.placed && verdictExact(chosen.verdict) &&
                         chosen.confidence >= params.minConfidence;
    const bool fuzzyOk = chosen.placed && verdictFuzzy(chosen.verdict) &&
                         chosen.confidence >= params.minConfidence;
    result.fuzzy = !exactOk && fuzzyOk;

    auto describe = [&]() {
        return QStringLiteral("anchor=%1 overlap=%2 residual=%3 rows=%4 "
                              "confidence=%5 (needs %6/1, %7 rows, %8) "
                              "informative=%9 inliers=%10 robust=%11 "
                              "thirds=%12/%13")
          .arg(chosen.anchor)
          .arg(chosen.verdict.rows)
          .arg(chosen.verdict.residual, 0, 'f', 2)
          .arg(chosen.verdict.agreement(), 0, 'f', 3)
          .arg(chosen.confidence, 0, 'f', 2)
          .arg(params.minRowMatchRatio, 0, 'f', 2)
          .arg(params.minConfidence, 0, 'f', 2)
          .arg(params.maxResidual, 0, 'f', 1)
          .arg(chosen.verdict.informative)
          .arg(chosen.verdict.informativeAgreement(), 0, 'f', 3)
          .arg(chosen.verdict.robustResidual, 0, 'f', 2)
          .arg(chosen.verdict.inlierThirds)
          .arg(chosen.verdict.informativeThirds);
    };

    if (!chosen.placed) {
        result.status = CanvasMatchResult::CannotPlace;
        result.detail = QStringLiteral("no position in the picture explains this "
                                       "frame (%1 probe rows, minimum overlap %2)")
                          .arg(probes.size())
                          .arg(minOverlap);
        return result;
    }
    if (!exactOk && !fuzzyOk) {
        result.status = CanvasMatchResult::CannotPlace;
        result.detail = describe();
        return result;
    }

    const QString fuzzyText =
      result.fuzzy ? QStringLiteral(" (hover-tolerant)") : QString();
    result.place = placeFrame(chosen.anchor, H, N, top, bottom);
    if (result.place.newRows() == 0) {
        result.status = CanvasMatchResult::NoChange;
        result.detail = describe() + fuzzyText +
                        QStringLiteral(" (the frame is already in the picture)");
        return result;
    }
    result.status = CanvasMatchResult::Matched;
    result.detail = describe() + fuzzyText +
                    QStringLiteral(" prepend=%1 append=%2")
                      .arg(result.place.prependRows)
                      .arg(result.place.appendRows);
    return result;
}

// ---------------------------------------------------------------------------
// Fixed chrome
// ---------------------------------------------------------------------------

FixedBands detectFixedBands(const QImage& previous,
                            const QImage& current,
                            const MatchParams& params)
{
    FixedBands bands;
    if (previous.isNull() || current.isNull() ||
        previous.size() != current.size()) {
        return bands;
    }
    const int H = current.height();
    const int W = current.width();
    if (H < 48 || W < 16) {
        return bands;
    }
    const QImage a = previous.format() == QImage::Format_RGB32
                       ? previous
                       : previous.convertToFormat(QImage::Format_RGB32);
    const QImage b = current.format() == QImage::Format_RGB32
                       ? current
                       : current.convertToFormat(QImage::Format_RGB32);
    const int columns = qBound(8, params.columns, W);

    // Per row: how much the two grabs differ in colour, and what colour the current
    // one is. Colour, not grey: a grey toolbar above a grey page is still a toolbar,
    // and the grey channel cannot tell it from a blank margin.
    QVector<qreal> difference(H);
    QVector<qreal> meanR(H);
    QVector<qreal> meanG(H);
    QVector<qreal> meanB(H);
    for (int y = 0; y < H; ++y) {
        const auto* left = reinterpret_cast<const QRgb*>(a.constScanLine(y));
        const auto* right = reinterpret_cast<const QRgb*>(b.constScanLine(y));
        qint64 dr = 0;
        qint64 dg = 0;
        qint64 db = 0;
        qint64 mr = 0;
        qint64 mg = 0;
        qint64 mb = 0;
        for (int c = 0; c < columns; ++c) {
            const int x = sampleX(c, columns, W);
            const QRgb p = left[x];
            const QRgb q = right[x];
            dr += qAbs(qRed(p) - qRed(q));
            dg += qAbs(qGreen(p) - qGreen(q));
            db += qAbs(qBlue(p) - qBlue(q));
            mr += qRed(q);
            mg += qGreen(q);
            mb += qBlue(q);
        }
        difference[y] = (qreal(dr) + dg + db) / (3.0 * columns);
        meanR[y] = qreal(mr) / columns;
        meanG[y] = qreal(mg) / columns;
        meanB[y] = qreal(mb) / columns;
    }

    // How much detail a row holds, as the mean distance of its samples from its own
    // mean. This is what tells a toolbar apart from a blank strip of page
    // background: both stay identical between two grabs while the content moves, but
    // only the toolbar has anything *inside* it. Measured within the row on purpose -
    // a row's mean colour barely moves when a title covers a tenth of the width, so
    // a band-level colour test misses exactly the bars that matter.
    auto rowDetail = [&](int y) {
        const auto* row = reinterpret_cast<const QRgb*>(b.constScanLine(y));
        qreal sum = 0;
        for (int c = 0; c < columns; ++c) {
            const int x = sampleX(c, columns, W);
            const QRgb p = row[x];
            sum += qAbs(qRed(p) - meanR[y]) + qAbs(qGreen(p) - meanG[y]) +
                   qAbs(qBlue(p) - meanB[y]);
        }
        return sum / (3.0 * columns);
    };

    // The stationary run at one edge of the frame.
    //
    // Not "stop at the first row that moved": a toolbar can hold something live - a
    // clock, a spinner, a caret - and one unstable row inside it would cut the bar in
    // half, leaving the lower half of it in the picture. Short holes are therefore
    // bridged. The run still refuses to *end* on a hole, so no moving content row is
    // ever counted as chrome.
    const qreal tolerance = params.identicalRowTolerance;
    constexpr int kHoleRows = 6;
    auto edgeRun = [&](bool fromTop) {
        int run = 0;
        int hole = 0;
        for (int i = 0; i < H; ++i) {
            const int y = fromTop ? i : H - 1 - i;
            if (difference[y] <= tolerance) {
                run = i + 1;
                hole = 0;
                continue;
            }
            if (++hole > kHoleRows) {
                break;
            }
        }
        return run;
    };
    const int topRun = edgeRun(true);
    const int bottomRun = edgeRun(false);
    if (topRun + bottomRun >= H) {
        // Nothing moved in this pair (or the runs meet in the middle): there is no
        // "chrome that stayed put while the content moved" to report.
        return bands;
    }

    const int minimum = qMax(4, H / 100);
    // A third, not an eighth. Browser chrome on a 200% display is about 160 physical
    // rows, and an eighth of a 950 row region is 119 - the very case this is for would
    // have been refused. Blank areas are kept out by requiring detail inside the band
    // (see below), so the cap no longer has to do that job, and a third is also the
    // most that can be cut without the content left too thin to place the next frame.
    const int cap = qMax(8, H / 3);
    auto chromeLike = [&](int lo, int hi) {
        const int run = hi - lo;
        if (run < minimum || run > cap || run * 3 > H) {
            return false;
        }
        // A bar holds something - a title, a button, a rounded input box, a shadow.
        // That is the only thing that separates it from a blank strip of page
        // background, and the two are otherwise indistinguishable: both are
        // *identical at the same screen position* while the content moves, and both
        // have a hard edge against whatever the page paints next to them. Deciding by
        // the edge (which this used to do, and which at the top of the region was
        // even taken as a perfect edge because there was nothing above it to compare
        // with) would cut a page's own blank margin out of the picture - silently
        // deleting content rows, and, worse, skipping that many rows of every frame.
        qreal detail = 0;
        for (int y = lo; y < hi; ++y) {
            detail = qMax(detail, rowDetail(y));
        }
        return detail > 6.0;
    };

    if (chromeLike(0, topRun)) {
        bands.top = topRun;
    }
    if (chromeLike(H - bottomRun, H)) {
        bands.bottom = bottomRun;
    }
    return bands;
}

// ---------------------------------------------------------------------------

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

// ---------------------------------------------------------------------------
// Self test
// ---------------------------------------------------------------------------

namespace {

// The picture a session would have built, described against the source page: the
// page row of picture row 0, and how many rows it holds. Enough to drive a whole
// capture - growth at both ends included - without a canvas, a window or a screen.
struct TestPicture
{
    QImage page;
    int width{ 0 };
    int height{ 0 };
    int startRow{ 0 };
    int rows{ 0 };

    RowSignature signature(int columns) const
    {
        return buildSignature(page.copy(0, startRow, width, rows), columns);
    }
    void apply(const CanvasMatchResult& result)
    {
        startRow -= result.place.prependRows;
        rows += result.place.newRows();
    }
    int bottomRow() const { return startRow + rows; }
};

} // namespace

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
    const MatchParams defaults;

    // Places `next` in a picture that holds exactly `previous`.
    auto place = [&](const QImage& previous,
                     const QImage& next,
                     const MatchParams& params = MatchParams(),
                     int hint = 0,
                     int radius = 0) {
        return matchFrameToCanvas(next, buildSignature(previous, params.columns),
                                  params, hint, radius);
    };

    // 1. Plain scrolling: the frame has to be placed exactly, and exactly the rows
    //    below the picture appended - not the whole frame.
    for (const int dy : { 137, 340, 480 }) {
        const QImage previous = page.copy(0, 1000, W, H);
        const QImage next = page.copy(0, 1000 + dy, W, H);
        const CanvasMatchResult result = place(previous, next);
        check(QStringLiteral("plain scroll dy=%1").arg(dy),
              result.matched() && result.anchor == dy &&
                result.place.appendRows == dy && result.place.prependRows == 0,
              result.detail);
    }

    // 2. A three-row scroll still has to be recognised (and be appended as three
    //    rows, not as a whole frame).
    {
        const QImage previous = page.copy(0, 1500, W, H);
        const QImage next = page.copy(0, 1503, W, H);
        const CanvasMatchResult result = place(previous, next);
        check(QStringLiteral("tiny scroll dy=3"),
              result.matched() && result.place.appendRows == 3,
              result.detail);
    }

    // 3. Frozen frame: placed, but nothing new - not a bogus 1-row scroll.
    {
        const QImage previous = page.copy(0, 2000, W, H);
        const CanvasMatchResult result = place(previous, previous);
        check(QStringLiteral("frozen frame -> no-change"),
              result.status == CanvasMatchResult::NoChange,
              result.detail);
    }

    // 4. Blank region (white page, caret-free): nothing to line the frame up with,
    //    so the honest answer is "cannot tell", not a guess.
    {
        QImage blank(W, H, QImage::Format_RGB32);
        blank.fill(Qt::white);
        const CanvasMatchResult result = place(blank, blank);
        check(QStringLiteral("blank region -> no structure"),
              result.status == CanvasMatchResult::NoStructure,
              result.detail);
    }

    // 5. Step larger than the picture: the overlap is too small to trust. It must
    //    say so instead of inventing a seam.
    {
        const QImage previous = page.copy(0, 1000, W, H);
        const QImage next = page.copy(0, 1000 + H - 6, W, H);
        const CanvasMatchResult result = place(previous, next);
        check(QStringLiteral("step with 6px overlap -> refused"),
              !result.matched(),
              QStringLiteral("%1 (%2)").arg(result.statusName(), result.detail));
    }

    // 5b. A step that leaves no overlap at all is not a match by any measure,
    //     however plausible an alignment of the repeated paragraphs looks.
    {
        const QImage previous = page.copy(0, 1000, W, H);
        const QImage next = page.copy(0, 1000 + H + 120, W, H);
        const CanvasMatchResult result = place(previous, next);
        check(QStringLiteral("step past the picture -> refused"),
              !result.matched(),
              QStringLiteral("%1 (%2)").arg(result.statusName(), result.detail));
    }

    // 6. Two unrelated frames (window replaced, page switched) are never stitched.
    {
        const QImage previous = makeNoise(W, H, 11);
        const QImage next = makeNoise(W, H, 12);
        const CanvasMatchResult result = place(previous, next);
        check(QStringLiteral("unrelated frames -> refused"),
              !result.matched(),
              QStringLiteral("%1 (%2)").arg(result.statusName(), result.detail));
    }

    // 7. Reverse scrolling extends the picture *upwards*: the newly revealed rows
    //    are prepended, and nothing is appended. This is the direction the first
    //    version of this feature refused outright.
    {
        const QImage previous = page.copy(0, 1800, W, H);
        const QImage next = page.copy(0, 1800 - 220, W, H);
        const CanvasMatchResult result = place(previous, next);
        check(QStringLiteral("reverse scroll -> prepends"),
              result.matched() && result.anchor == -220 &&
                result.place.prependRows == 220 && result.place.prependFrom == 0 &&
                result.place.appendRows == 0,
              result.detail);
    }

    // 8. Repeated texture without any unique landmark: several offsets fit equally
    //    well, so the honest answer is "cannot tell", not a guess.
    {
        const QImage tiled = makePage(W, 3000, 7, 0, 0, true);
        const QImage previous = tiled.copy(0, 1000, W, H);
        const QImage next = tiled.copy(0, 1000 + 240, W, H);
        const CanvasMatchResult result = place(previous, next);
        check(QStringLiteral("periodic texture -> refused or exact"),
              !result.matched() || (result.anchor % 120) == 0,
              QStringLiteral("%1 anchor=%2 (%3)")
                .arg(result.statusName())
                .arg(result.anchor)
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
        const FixedBands bands = detectFixedBands(previous, next);
        // The dangerous half is the bottom: those rows are dropped from every
        // append, so a false bottom band deletes content. A top band only trims
        // what the matcher compares, which is why it is less harmful - it is still
        // wrong here and reported as such.
        check(QStringLiteral("uniform margins are never chrome"),
              bands.bottom == 0 && bands.top == 0,
              QStringLiteral("top=%1 bottom=%2").arg(bands.top).arg(bands.bottom));
    }

    // 9. Fixed header/footer: a browser toolbar above, an input box below. Both are
    //    painted at the same screen position in every frame, independent of the
    //    content that scrolls underneath - which is exactly why they must not be
    //    appended at every seam, and how they are recognised.
    {
        QImage previous = page.copy(0, 900, W, H);
        QImage next = page.copy(0, 1200, W, H);
        const int stickyTop = 72;
        const int stickyBottom = 54;
        for (QImage* frame : { &previous, &next }) {
            QPainter painter(frame);
            painter.fillRect(QRect(0, 0, W, stickyTop), QColor(32, 60, 96));
            painter.fillRect(QRect(12, stickyTop / 2 - 4, 140, 8), Qt::white);
            painter.fillRect(QRect(0, H - stickyBottom, W, stickyBottom),
                             QColor(52, 52, 58));
            painter.fillRect(QRect(20, H - stickyBottom + 16, W - 40, 22),
                             Qt::white);
            painter.end();
        }
        const FixedBands bands = detectFixedBands(previous, next);
        check(QStringLiteral("sticky bars detected from two grabs"),
              qAbs(bands.top - stickyTop) <= 6 &&
                qAbs(bands.bottom - stickyBottom) <= 6,
              QStringLiteral("top=%1 bottom=%2").arg(bands.top).arg(bands.bottom));

        // Nothing declared: the matcher has to find the anchor anyway. The bars are
        // identical in both frames, so they disagree with the picture at every
        // offset - which is what makes them edge runs instead of evidence.
        const CanvasMatchResult blind = place(previous, next);
        check(QStringLiteral("sticky bars: placed blind"),
              blind.matched() && blind.anchor == 300,
              blind.detail);

        // The caller adopts the bands *from this same match* and recomputes what to
        // keep: the rows under the bar are lost (they never differ), the bar itself
        // never enters the picture.
        const PlaceResult placed =
          placeFrame(blind.anchor, H, H, bands.top, bands.bottom);
        check(QStringLiteral("sticky bars: bar never appended"),
              placed.appendRows + placed.prependRows == 300 - stickyBottom,
              QStringLiteral("append=%1 prepend=%2 (want %3)")
                .arg(placed.appendRows)
                .arg(placed.prependRows)
                .arg(300 - stickyBottom));

        // ... and with the bars declared, the matcher still finds the real anchor
        // instead of locking onto them. The picture here *is* one frame, so its own
        // bottom bar still sits in the raw rows the frame is compared against -
        // which is why this is judged on the anchor and the acceptance, not on a
        // perfect row count.
        MatchParams ignore;
        ignore.ignoreTop = bands.top;
        ignore.ignoreBottom = bands.bottom;
        const CanvasMatchResult declared = place(previous, next, ignore);
        check(QStringLiteral("sticky bars: declared bands give the same anchor"),
              declared.matched() && declared.anchor == 300 &&
                declared.residual < ignore.maxResidual,
              QStringLiteral("anchor=%1 rows=%2 residual=%3")
                .arg(declared.anchor)
                .arg(declared.rowMatchRatio, 0, 'f', 3)
                .arg(declared.residual, 0, 'f', 2));
    }

    // 9b. Browser chrome is tall: at 200% scaling a tab strip plus an address bar is
    //     most of a sixth of a 950 row region, and an eighth-of-the-frame cap refused
    //     exactly the case this feature exists for.
    {
        QImage previous = page.copy(0, 900, W, H);
        QImage next = page.copy(0, 1200, W, H);
        const int chrome = 160; // well past H/8 = 75
        for (QImage* frame : { &previous, &next }) {
            QPainter painter(frame);
            painter.fillRect(QRect(0, 0, W, chrome), QColor(28, 34, 44));
            painter.fillRect(QRect(10, 20, 120, 10), Qt::gray);
            painter.fillRect(QRect(10, 80, 300, 22), QColor(64, 68, 76));
            painter.end();
        }
        const FixedBands bands = detectFixedBands(previous, next);
        check(QStringLiteral("tall browser chrome is a bar"),
              qAbs(bands.top - chrome) <= 6,
              QStringLiteral("top=%1 want=%2").arg(bands.top).arg(chrome));
    }

    // 9c. A bar is allowed to hold something live - a clock, a spinner, a caret. One
    //     unstable line inside the bar must not cut it in half: the lower half would
    //     stay in the picture, which is the whole failure this path exists to avoid.
    {
        QImage previous = page.copy(0, 900, W, H);
        QImage next = page.copy(0, 1200, W, H);
        const int stickyTop = 72;
        for (QImage* frame : { &previous, &next }) {
            QPainter painter(frame);
            painter.fillRect(QRect(0, 0, W, stickyTop), QColor(32, 60, 96));
            painter.fillRect(QRect(12, stickyTop / 2 - 4, 140, 8), Qt::white);
            painter.end();
        }
        QPainter one(&previous); // the live element, in a different state per frame
        one.fillRect(QRect(220, 30, 260, 6), QColor(250, 250, 250));
        one.end();
        QPainter two(&next);
        two.fillRect(QRect(220, 30, 260, 6), QColor(20, 20, 20));
        two.end();
        const FixedBands bands = detectFixedBands(previous, next);
        check(QStringLiteral("a live element does not split a bar"),
              qAbs(bands.top - stickyTop) <= 1,
              QStringLiteral("top=%1 want=%2").arg(bands.top).arg(stickyTop));
    }

    // 10. What the capture loop asks every tick: "has anything on screen changed?"
    //     Identical grabs are quiet, a scrolled one is not.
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
        // A blinking caret inside an otherwise still frame must not look like a
        // scroll (it changes a handful of pixels).
        QImage blinking = a;
        QPainter painter(&blinking);
        painter.fillRect(QRect(300, 280, 2, 18), Qt::black);
        painter.end();
        check(QStringLiteral("stability: caret blink"),
              frameDifference(a, blinking) < 1.2,
              QString::number(frameDifference(a, blinking)));
    }

    // 11. A large step - nearly five screens - is placeable as long as the picture
    //     is tall enough to contain it. This is the property that makes fast
    //     scrolling work: the frame is compared with the picture, not with the frame
    //     before it.
    {
        const QImage picture = page.copy(0, 300, W, 3200);
        const QImage next = page.copy(0, 300 + 2900, W, H);
        const CanvasMatchResult result =
          matchFrameToCanvas(next, buildSignature(picture, defaults.columns));
        check(QStringLiteral("step larger than a screen"),
              result.matched() && result.anchor == 2900 &&
                result.place.appendRows == 300,
              QStringLiteral("%1 anchor=%2 append=%3 %4")
                .arg(result.statusName())
                .arg(result.anchor)
                .arg(result.place.appendRows)
                .arg(result.detail));
    }

    // 12. A whole capture, one step at a time: twelve steps of 400 rows down, each
    //     one appended exactly, ending at exactly the page row it should.
    const QImage longPage = makePage(W, 9000, 424242);
    {
        TestPicture picture{ longPage, W, H, 1000, H };
        int frameTop = 1000;
        int worstError = 0;
        QString firstBad;
        for (int step = 0; step < 12; ++step) {
            frameTop += 400;
            const CanvasMatchResult result = matchFrameToCanvas(
              longPage.copy(0, frameTop, W, H), picture.signature(defaults.columns));
            if (result.place.appendRows != 400 || result.place.prependRows != 0) {
                const int error = qAbs(result.place.appendRows - 400);
                if (error > worstError) {
                    worstError = error;
                    firstBad = QStringLiteral("step %1: %2").arg(step).arg(result.detail);
                }
            }
            picture.apply(result);
        }
        check(QStringLiteral("twelve steps down, every row once"),
              picture.startRow == 1000 && picture.rows == H + 12 * 400 &&
                worstError == 0,
              QStringLiteral("start=%1 rows=%2 want=%3 %4")
                .arg(picture.startRow)
                .arg(picture.rows)
                .arg(H + 12 * 400)
                .arg(firstBad));
    }

    // 13. ... then scrolling back up: rows already captured add nothing, and rows
    //     above the first one are prepended exactly once. The bottom of the picture
    //     must not move at all.
    {
        TestPicture picture{ longPage, W, H, 1000, H };
        int frameTop = 1000;
        for (int step = 0; step < 10; ++step) {
            frameTop += 400;
            picture.apply(matchFrameToCanvas(
              longPage.copy(0, frameTop, W, H), picture.signature(defaults.columns)));
        }
        const int bottomBefore = picture.bottomRow();
        int prepended = 0;
        int duplicated = 0;
        for (int step = 0; step < 16; ++step) {
            frameTop -= 300;
            const CanvasMatchResult result = matchFrameToCanvas(
              longPage.copy(0, frameTop, W, H), picture.signature(defaults.columns));
            const int wanted = qMax(0, picture.startRow - frameTop);
            if (result.place.prependRows != wanted) {
                ++duplicated;
            }
            if (result.place.appendRows != 0) {
                ++duplicated;
            }
            prepended += result.place.prependRows;
            picture.apply(result);
        }
        check(QStringLiteral("scrolling back up prepends, never duplicates"),
              duplicated == 0 && picture.startRow == 200 &&
                picture.bottomRow() == bottomBefore && prepended == 800,
              QStringLiteral("start=%1 rows=%2 bottom=%3 (was %4) prepended=%5")
                .arg(picture.startRow)
                .arg(picture.rows)
                .arg(picture.bottomRow())
                .arg(bottomBefore)
                .arg(prepended));
    }

    // 14. A hint narrows the search without changing the answer - and a hint that
    //     points at the wrong place falls back to the whole picture instead of
    //     refusing the frame.
    {
        const QImage previous = page.copy(0, 1000, W, H);
        const QImage next = page.copy(0, 1400, W, H);
        const CanvasMatchResult hinted = place(previous, next, MatchParams(), 400, 260);
        const CanvasMatchResult misled = place(previous, next, MatchParams(), 60, 260);
        check(QStringLiteral("hint: correct hint places exactly"),
              hinted.matched() && hinted.anchor == 400, hinted.detail);
        check(QStringLiteral("hint: wrong hint still finds the frame"),
              misled.matched() && misled.anchor == 400, misled.detail);
    }

    // 15. The picture's signature can be a view over somebody else's buffer (the
    //     stitch canvas owns it). It has to produce exactly the same verdict as an
    //     owning signature, or the canvas and the matcher disagree about the
    //     picture row by row.
    {
        const QImage previous = page.copy(0, 1000, W, H);
        const QImage next = page.copy(0, 1337, W, H);
        const RowSignature owned = buildSignature(previous, defaults.columns);
        const RowSignature view = RowSignature::view(owned.data.constData(),
                                                     owned.columns,
                                                     owned.height,
                                                     owned.columns);
        const CanvasMatchResult viaView = matchFrameToCanvas(next, view);
        const CanvasMatchResult viaOwned = matchFrameToCanvas(next, owned);
        check(QStringLiteral("signature view matches the owned signature"),
              viaView.matched() && viaOwned.matched() &&
                viaView.anchor == viaOwned.anchor &&
                viaView.place.appendRows == viaOwned.place.appendRows,
              QStringLiteral("view=%1/%2 owned=%3/%4")
                .arg(viaView.anchor)
                .arg(viaView.place.appendRows)
                .arg(viaOwned.anchor)
                .arg(viaOwned.place.appendRows));
    }

    // 16. Hover highlight. A pointer resting over the region lets :hover repaint a
    //     screen-fixed band in every grab, so the content scrolling underneath is
    //     tinted in the frame while the earlier copy baked into the picture is not
    //     (and the picture's own strip from the first frame stays tinted for good).
    //     The overlap therefore disagrees on a minority of rows - on the first
    //     step two bands, the current highlight and the stale one - while the rest
    //     is still pixel-identical. The matcher has to place the frame through the
    //     robust path instead of refusing the whole capture.
    {
        const QColor hover(40, 90, 180);
        QImage picture =
          tintedBand(page.copy(0, 1000, W, H), 216, 276, hover, 120);
        int frameTop = 1000;
        int badSteps = 0;
        int fuzzySteps = 0;
        QString firstProblem;
        for (int step = 1; step <= 8; ++step) {
            frameTop += 180;
            const QImage frame =
              tintedBand(page.copy(0, frameTop, W, H), 216, 276, hover, 120);
            const CanvasMatchResult result =
              matchFrameToCanvas(frame, buildSignature(picture, defaults.columns));
            if (!result.matched() || result.anchor != step * 180 ||
                result.place.appendRows != 180 || result.place.prependRows != 0) {
                ++badSteps;
                if (firstProblem.isEmpty()) {
                    firstProblem = QStringLiteral("step %1: %2 (%3)")
                                     .arg(step)
                                     .arg(result.statusName(), result.detail);
                }
            } else if (result.fuzzy) {
                ++fuzzySteps;
            }
            if (result.matched() && result.place.appendRows > 0) {
                picture = appendRows(
                  picture,
                  frame.copy(0, frame.height() - result.place.appendRows,
                             frame.width(), result.place.appendRows));
            }
        }
        check(QStringLiteral("hover highlight band -> placed every step"),
              badSteps == 0 && fuzzySteps > 0,
              firstProblem.isEmpty()
                ? QStringLiteral("8 steps, fuzzy=%1").arg(fuzzySteps)
                : firstProblem);
    }

    // 16b. Heavier hover: the stale highlight already in the picture and the live
    //      one together cover about a third of the first overlap. Still a bounded
    //      minority of structured rows, so it must place.
    {
        const QColor hover(180, 70, 40);
        QImage picture = tintedBand(page.copy(0, 1000, W, H), 210, 280, hover, 130);
        const QImage frame =
          tintedBand(page.copy(0, 1200, W, H), 210, 280, hover, 130);
        const CanvasMatchResult result =
          matchFrameToCanvas(frame, buildSignature(picture, defaults.columns));
        check(QStringLiteral("hover covering ~1/3 of overlap -> placed"),
              result.matched() && result.anchor == 200 &&
                result.place.appendRows == 200,
              result.detail);
    }

    // 16c. Bounded tolerance: replace half of the overlap's rows with unrelated
    //      noise - a different page or a modal covering half the region is not
    //      "hover noise" and must still be refused.
    {
        const QImage previous = page.copy(0, 1000, W, H);
        const QImage next = page.copy(0, 1400, W, H); // overlap = frame rows 0..200
        QImage corrupted = next.convertToFormat(QImage::Format_RGB32);
        const QImage noise = makeNoise(W, 110, 77);
        const int bytes = W * 4;
        for (int y = 0; y < noise.height(); ++y) {
            std::memcpy(corrupted.scanLine(y), noise.constScanLine(y), bytes);
        }
        const CanvasMatchResult result = place(previous, corrupted);
        check(QStringLiteral("half the overlap replaced by noise -> refused"),
              !result.matched(),
              QStringLiteral("%1 (%2)").arg(result.statusName(), result.detail));
    }

    // 16d. A different page is not rescued by a hover tint either.
    {
        const QImage other = makePage(W, 3000, 20261216);
        const QImage previous = page.copy(0, 1000, W, H);
        const QImage stranger =
          tintedBand(other.copy(0, 1300, W, H), 210, 270, QColor(40, 90, 180), 120);
        const CanvasMatchResult result = place(previous, stranger);
        check(QStringLiteral("hover-tinted different page -> refused"),
              !result.matched(),
              QStringLiteral("%1 (%2)").arg(result.statusName(), result.detail));
    }

    // 16e. Periodic texture is still ambiguous under a hover band: a run of
    //      matching rows that repeats everywhere must not pass on the robust path.
    {
        const QImage tiled = makePage(W, 3000, 7, 0, 0, true);
        const QImage previous =
          tintedBand(tiled.copy(0, 1000, W, H), 200, 260, QColor(40, 90, 180), 120);
        const QImage next =
          tintedBand(tiled.copy(0, 1240, W, H), 200, 260, QColor(40, 90, 180), 120);
        const CanvasMatchResult result = place(previous, next);
        check(QStringLiteral("periodic texture with hover -> refused or exact"),
              !result.matched() || (result.anchor % 120) == 0,
              QStringLiteral("%1 anchor=%2 (%3)")
                .arg(result.statusName())
                .arg(result.anchor)
                .arg(result.detail));
    }

    return failures;
}

} // namespace scroll
