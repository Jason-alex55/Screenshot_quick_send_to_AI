// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

// Vertical overlap estimation for scroll capture.
//
// The capture loop grabs the same screen region over and over while the user (or
// the automatic scroller) moves the content. Between two grabs the content has
// moved up by `dy` pixels, so the frames share everything below the newly
// revealed strip. This file answers exactly one question, in one pixel space:
//
//     "how many rows did the content move, and can I trust that number?"
//
// It is deliberately free of Qt widgets, timers and Win32 calls: it takes two
// QImages of identical size (a frame in *physical* pixels of the captured region,
// never a preview, never a scaled copy) and returns a verdict with the evidence
// that produced it. That makes the interesting cases - repeated textures, blank
// areas, a jump larger than the overlap, reverse scrolling, a frozen frame -
// testable without a desktop (see scrollMatcherSelfTest()).

#include <QImage>
#include <QString>
#include <QVector>

namespace scroll {

// Row samples shared by every comparison on the same frame pair: `columns`
// evenly spaced pixels per row, one byte each. Grayscale on purpose - scroll
// matching needs structure, not colour, and one byte per sample keeps the search
// cheap enough to run inside a capture tick.
struct RowSignature
{
    int width{ 0 };
    int height{ 0 };
    int columns{ 0 };
    QVector<quint8> data; // height * columns

    bool isValid() const { return columns > 0 && height > 0; }
    const quint8* row(int y) const
    {
        return data.constData() + qsizetype(y) * columns;
    }
};

// Builds the signature of `image`. `columns` is clamped to the image width.
RowSignature buildSignature(const QImage& image, int columns);

// Mean absolute difference (0..255) between the two signatures at row offset
// `dy`: signature `a` row y+dy against signature `b` row y. Zero means the two
// frames agree exactly there.
qreal signatureDifference(const RowSignature& a,
                          const RowSignature& b,
                          int dy,
                          int rowStride = 1,
                          int columnStride = 1);

struct MatchParams
{
    // Sampling used for the search. 64 columns is enough to lock onto text and
    // still cheap: a 1200-row region costs ~77k byte comparisons per candidate.
    int columns{ 64 };
    // A match must keep at least this much of the previous frame, in rows. Below
    // this the scroll step was too large for the overlap to mean anything.
    int minOverlapPx{ 40 };
    // ... and at least this share of the frame, so a short region is not judged
    // by a handful of rows.
    qreal minOverlapRatio{ 0.10 };
    // Largest shift searched; 0 = derived from the frame height and the minimum
    // overlap. A region is never assumed to have scrolled by more than its own
    // height.
    int maxShiftPx{ 0 };
    // Rows at the top and bottom of the region that are ignored while matching:
    // a fixed header/footer does not move with the content and would otherwise
    // dominate the score. Adjustable from the capture bar (see FixedBands).
    int ignoreTop{ 0 };
    int ignoreBottom{ 0 };
    // Mean absolute difference above this is not a match, whatever the ranking
    // says: two different pages can still produce a "best" offset.
    qreal maxResidual{ 34.0 };
    // Share of the overlapping rows that has to agree almost exactly
    // (rowResidual <= rowTolerance). A real scroll makes *every* overlapping row
    // identical - only a caret, an animation or a lazily loaded image differ.
    // A coincidental alignment of a repetitive page matches a few rows well and
    // the rest badly, which the mean alone happily averages away.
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
    // The best offset must beat the best *unrelated* offset by this factor. This
    // is what rejects repeated textures (rows of identical icons, tiled
    // backgrounds), where several offsets score equally well.
    qreal minConfidence{ 1.22 };
    // Offsets closer than this to the winner are not counted as the runner-up:
    // they are the same peak, seen one pixel off.
    int peakExclusionPx{ 12 };
    // Frames whose mean difference is below this are considered identical, so the
    // capture loop does not append anything (and does not mistake a frozen frame
    // for a very small scroll).
    qreal identicalTolerance{ 1.2 };
};

// Rows at the top and bottom of a frame that did not move when the content did:
// a fixed toolbar, an input box, a sticky footer.
struct FixedBands
{
    int top{ 0 };
    int bottom{ 0 };
    bool any() const { return top > 0 || bottom > 0; }
};

struct MatchResult
{
    enum Status
    {
        // dy > 0 and the evidence was strong enough to append rows.
        Matched,
        // The two frames are the same picture: nothing to append.
        NoChange,
        // The previous frame was found inside the new one, but *lower*: the
        // content moved down, i.e. the user scrolled up. Appending would produce
        // a duplicated block, so it is reported and refused.
        Backward,
        // Best offset leaves less overlap than minOverlapPx: the scroll step was
        // too large to stitch reliably.
        NoOverlap,
        // Something scored best, but not clearly enough (or the residual is too
        // high) - repeated textures, animation, a different page.
        NotConfident,
        // Frames could not be compared at all (size mismatch, empty frame).
        Invalid,
    };

    Status status{ Invalid };
    int dy{ 0 };         // rows the content moved up (positive = scrolled down)
    int overlap{ 0 };    // rows of the previous frame confirmed in the new one
    qreal residual{ 0 }; // mean absolute difference over that overlap
    qreal rowMatchRatio{ 0 }; // share of overlap rows that agree (see params)
    qreal contentResidual{ 0 }; // difference between the fixed bands, if any
    qreal confidence{ 0 }; // runner-up residual / winner residual
    // Bands that did not move while the content did. Filled in only for a
    // confident match, and computed from the two frames the match actually used:
    // asking the session to recompute them later cannot work, because by then the
    // "previous frame" is the new one and every row looks fixed.
    FixedBands fixedBands;
    QString detail;      // human-readable reason, safe to show in the capture bar

    bool matched() const { return status == Matched && dy > 0; }
    QString statusName() const;
};

// Estimates the vertical movement between two same-sized frames of one region.
// Never throws, never blocks on anything but arithmetic.
MatchResult matchVertical(const QImage& previous,
                          const QImage& next,
                          const MatchParams& params = MatchParams());

// Rows at the top/bottom of the region that stayed identical at the same screen
// position while the content between them moved: a fixed header or footer. Only
// meaningful for a pair of frames that really scrolled (call it with the dy of a
// successful match); the bands are reported so the caller can stop them from
// being appended again and again at every seam.
// Mean absolute difference between two frames of the same size, sampled. Used by
// the capture loop to decide that the picture has stopped moving (animation or an
// in-flight scroll finished) before it spends a match on it.
qreal frameDifference(const QImage& a, const QImage& b, int sampleStride = 2);

// Deterministic sample set with known offsets, run by `AIShot.exe --scroll-test`.
// Returns the number of failed checks; `report` receives one line per check.
int scrollMatcherSelfTest(QStringList* report);

} // namespace scroll
