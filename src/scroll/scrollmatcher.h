// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

// Where a frame belongs in the picture being stitched.
//
// Scroll capture grabs the same screen region over and over while the content
// moves. Every frame has the same size and the same pixel scale; the only unknown
// is *which part of the picture it shows*. This file answers exactly one question,
// in one pixel space:
//
//     "which row of the stitched picture is row 0 of this frame,
//      and which of its rows are new?"
//
// Asking it of the *picture* instead of the previous frame is what makes fast
// scrolling work: two consecutive frames can only share one screen of content,
// while the picture keeps everything captured so far - so a step of three screens
// is still placeable. It also makes the direction fall out of the answer instead of
// being a special case: a frame that lands above the top of the picture extends it
// upwards, one that lands below extends it downwards, one that lands inside adds
// nothing (the user scrolled back over what is already captured).
//
// It is deliberately free of Qt widgets, timers and Win32 calls, so the interesting
// cases - large steps, reverse scrolling, repeated textures, blank areas, fixed
// toolbars - are testable without a desktop (see scrollMatcherSelfTest()).

#include <QImage>
#include <QString>
#include <QVector>

namespace scroll {

// Grey row samples: `columns` evenly spaced pixels per row, one byte each. Grey on
// purpose - scroll matching needs structure, not colour, and one byte per sample
// keeps the search cheap enough to run between two capture ticks.
//
// A signature can either own its bytes (a frame, built by buildSignature) or point
// at somebody else's buffer through `external`/`stride`. The picture's signature
// lives in the stitch canvas and is grown strip by strip; copying twenty thousand
// rows for every frame would cost more than the match it feeds.
struct RowSignature
{
    int width{ 0 };
    int height{ 0 };
    int columns{ 0 };
    QVector<quint8> data;      // height * columns, when this owns its rows
    const quint8* external{ nullptr };
    int stride{ 0 };

    bool isValid() const { return columns > 0 && height > 0 && row(0) != nullptr; }
    const quint8* row(int y) const
    {
        return external != nullptr
                 ? external + qsizetype(y) * stride
                 : data.constData() + qsizetype(y) * columns;
    }

    // Non-owning view. `stride` is the distance between two rows in bytes.
    static RowSignature view(const quint8* rows, int stride, int height, int columns)
    {
        RowSignature signature;
        signature.width = columns;
        signature.height = height;
        signature.columns = columns;
        signature.external = rows;
        signature.stride = stride;
        return signature;
    }
};

// Builds the signature of `image`. `columns` is clamped to the image width.
RowSignature buildSignature(const QImage& image, int columns);

// Samples one row of `image` into `out` (exactly `columns` bytes), using the same x
// positions as buildSignature. Appending a strip of the picture must produce the
// same bytes a full rebuild would, or the picture and its signature drift apart and
// every later match is against the wrong rows.
void sampleRowSignature(const QImage& image, int y, int columns, quint8* out);

// Mean absolute difference (0..255) between the two signatures at row offset `dy`:
// signature `a` row y+dy against signature `b` row y.
qreal signatureDifference(const RowSignature& a,
                          const RowSignature& b,
                          int dy,
                          int rowStride = 1,
                          int columnStride = 1);

struct MatchParams
{
    // Sampling used for the search. 64 columns is enough to lock onto text and
    // still cheap: a probe row costs 32 byte comparisons per picture row.
    int columns{ 64 };
    // A match must keep at least this much of the frame, in rows. Below this the
    // step was too large for the overlap to mean anything.
    int minOverlapPx{ 40 };
    // ... and at least this share of the frame, so a short region is not judged by
    // a handful of rows. A tenth was enough while every frame had to overlap the
    // frame before it; now that frames are placed against the picture, the share can
    // be raised, and it buys the one thing that mattered: a coincidence between a
    // small slice of two pages can no longer pass as a placement (measured: 69 rows
    // of a synthetic page lined up by accident, and eleven per cent let it through).
    // A fifth caps one step at four fifths of the region - at the capture cadence
    // that is more than a wheel can move.
    qreal minOverlapRatio{ 0.20 };
    // Rows at the top and bottom of the region that are ignored while matching: a
    // fixed header/footer does not move with the content and would otherwise
    // dominate the score. Adjustable from the capture bar (see FixedBands).
    int ignoreTop{ 0 };
    int ignoreBottom{ 0 };
    // A probe row is considered "found" in a picture row below this mean
    // difference. Real scrolling content is pixel identical, so this only has to
    // absorb compositing noise.
    qreal probeTolerance{ 14.0 };
    // Mean absolute difference above this is not a match, whatever the ranking
    // says: two different pages can still produce a "best" offset.
    qreal maxResidual{ 34.0 };
    // Share of the overlapping rows that has to agree almost exactly
    // (per-row difference <= rowTolerance). A real scroll makes *every* overlapping
    // row identical - only a caret, an animation or a lazily loaded image differ.
    // A coincidental alignment of a repetitive page matches a few rows well and the
    // rest badly, which the mean alone happily averages away.
    qreal minRowMatchRatio{ 0.85 };
    // Same test, relaxed for the case where *all* the disagreement sits in a run
    // touching the top or the bottom of the overlap. That is a fixed toolbar or a
    // chat input box, not a wrong offset - and on a page with a tall enough bar the
    // strict ratio would refuse every single match and the capture would never
    // start. A genuinely wrong offset disagrees in the middle as well, so this
    // relaxation cannot let one through.
    qreal minRowMatchRatioWithChrome{ 0.55 };
    // The rows between the edge runs are the ones the offset was proved on. They
    // are compared tightly: a wrong offset never matches them closely, however
    // neatly it lines up the edges.
    qreal chromeResidualLimit{ 8.0 };
    qreal rowTolerance{ 10.0 };

    // --- Hover-tolerant ("fuzzy") matching ---------------------------------
    //
    // A pointer resting over the region lets CSS :hover repaint whatever sits
    // under it. The highlighted screen band therefore shows different content in
    // every grab, and the strip of the picture baked from an earlier grab keeps
    // its highlight for good. Comparing frame against picture then disagrees on a
    // minority of rows - sometimes two bands (the current highlight and the stale
    // one already in the picture) - while the rest is still pixel-identical.
    //
    // These rows are evidence too, just the other way round: a row is informative
    // only if it has horizontal detail AND differs from its neighbours vertically
    // (a blank line, or the interior of a solid block/photo-like band that looks
    // the same for dozens of offsets, proves nothing about position). Fuzzy
    // matching is judged only on informative rows. If at most `maxOutlierRatio` of
    // them disagree, the rest agree within `rowTolerance` at an overwhelming share
    // (`fuzzyMinInlierRatio`), their mean difference is tiny (`fuzzyResidualLimit`),
    // they cover at least two thirds of the overlap, and the anchor still beats
    // every runner-up by `minConfidence`, the frame is placed - "fuzzy" only in
    // tolerating known hover noise, never in accepting a rough or ambiguous
    // alignment.
    qreal structureFloor{ 4.0 };
    qreal verticalFloor{ 3.0 };
    // When ranking candidate anchors an informative row's difference is capped
    // here: a hovered band still costs something (so "matches half the rows by
    // coincidence" never ties a true match), while one grossly repainted band is
    // not allowed to outweigh every row that still agrees.
    qreal outlierCap{ 30.0 };
    qreal maxOutlierRatio{ 0.40 };
    qreal fuzzyMinInlierRatio{ 0.58 };
    qreal fuzzyResidualLimit{ 5.0 };
    int minFuzzyRows{ 12 };
    // The best offset must beat the best *unrelated* offset by this factor. This is
    // what rejects repeated textures (rows of identical icons, tiled backgrounds),
    // where several offsets score equally well.
    qreal minConfidence{ 1.22 };
    // Offsets closer than this to the winner are not counted as the runner-up: they
    // are the same peak, seen one pixel off.
    int peakExclusionPx{ 12 };
    // Two rows of consecutive grabs whose mean colour difference stays below this
    // are "identical at the same screen position" - the definition of chrome.
    qreal identicalRowTolerance{ 3.0 };
};

// Rows at the top and bottom of a frame that did not move when the content did: a
// fixed toolbar, an input box, a sticky footer.
struct FixedBands
{
    int top{ 0 };
    int bottom{ 0 };
    bool any() const { return top > 0 || bottom > 0; }
};

// What a frame adds to a picture of `canvasRows` rows once it is placed at `anchor`
// (the picture row that frame row 0 lands on). Pure arithmetic, exposed because the
// caller has to run it a second time when it adopts the bands that the same match
// just revealed.
struct PlaceResult
{
    int prependFrom{ 0 };   // first frame row to prepend
    int prependRows{ 0 };
    int appendFrom{ 0 };    // first frame row to append
    int appendRows{ 0 };
    int newRows() const { return prependRows + appendRows; }
};

PlaceResult placeFrame(int anchor,
                       int frameHeight,
                       int canvasRows,
                       int topBand,
                       int bottomBand);

struct CanvasMatchResult
{
    enum Status
    {
        // Placed, and it extends the picture at the top and/or the bottom.
        Matched,
        // Placed, but every row it shows is already in the picture: the user
        // scrolled back over captured content. Nothing to append, nothing wrong.
        NoChange,
        // No position in the picture explains this frame - a different page, a
        // modal, or a step so large that no row of it is in the picture any more.
        CannotPlace,
        // The frame has no recognisable detail (a solid colour, a blank page), so
        // there is nothing to line it up with. Refusing is the honest answer.
        NoStructure,
        // Frames could not be compared at all (empty frame, empty picture).
        Invalid,
    };

    Status status{ Invalid };
    int anchor{ 0 };            // picture row of frame row 0; may be negative
    PlaceResult place;
    int overlap{ 0 };           // rows of the frame confirmed against the picture
    qreal residual{ 0 };        // mean difference over that overlap
    qreal rowMatchRatio{ 0 };   // share of overlap rows that agree (see params)
    qreal contentResidual{ 0 }; // difference between the fixed edge runs, if any
    qreal confidence{ 0 };      // runner-up residual / winner residual
    // Robust (hover-tolerant) evidence: computed on informative rows only (rows
    // with horizontal detail and vertical variation). When `fuzzy` is true the
    // frame passed through that path instead of the strict every-row gate; the
    // strict numbers above are still reported for the log.
    bool fuzzy{ false };
    int informativeRows{ 0 };
    qreal inlierRatio{ 0 };     // agreeing informative rows / informative rows
    qreal robustResidual{ 0 };  // mean difference of the best (1 - outlier) rows
    // Edge runs of the winning offset: rows at the top of the frame that disagree
    // with everything, i.e. a bar that does not scroll. Reported so the caller can
    // stop them from being prepended again at every seam.
    int edgeTop{ 0 };
    int edgeBottom{ 0 };
    QString detail;             // human-readable reason, safe to show in the bar

    bool matched() const { return status == Matched; }
    QString statusName() const;
};

// Places `frame` inside `picture`.
//
// `hintAnchor`/`hintRadius` restrict the first attempt to the neighbourhood of the
// last known position: on a twenty thousand row picture that is the difference
// between a millisecond and ten. When that window yields nothing the whole picture
// is searched before the frame is refused, so the hint can never lose a match.
CanvasMatchResult matchFrameToCanvas(const QImage& frame,
                                     const RowSignature& picture,
                                     const MatchParams& params = MatchParams(),
                                     int hintAnchor = 0,
                                     int hintRadius = 0);

// Rows at the top and bottom of consecutive grabs that are pixel identical *at the
// same screen position* while the content between them moved: a fixed toolbar, an
// input box, a chat footer. Measured in colour, not grey, because a grey bar can
// hide behind a grey page - and guarded against blank margins, which are identical
// for the same reason a bar is but must never be dropped from the picture.
FixedBands detectFixedBands(const QImage& previous,
                            const QImage& current,
                            const MatchParams& params = MatchParams());

// Mean absolute difference between two frames of the same size, sampled. Used by
// the capture loop to skip a grab in which nothing on screen changed.
qreal frameDifference(const QImage& a, const QImage& b, int sampleStride = 2);

// Deterministic sample set with known offsets, run by `AIShot.exe --scroll-test`.
// Returns the number of failed checks; `report` receives one line per check.
int scrollMatcherSelfTest(QStringList* report);

} // namespace scroll
