// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

// The picture being stitched, growing at both ends.
//
// Rows arrive as strips copied straight out of the captured frames, so the result
// is exactly the pixels that came off the screen, in the order they appeared -
// never rescaled, never blended, which is what keeps text from ghosting at a seam.
//
// Growth is bidirectional because scrolling up is a normal thing to do: prepending
// a strip only moves the start pointer inside a buffer that already has room above
// its first row. Without that headroom every upward step would memmove the whole
// picture, and a 320 MB picture does not want to be moved once per frame.
//
// The canvas also owns the picture's grey signature, grown strip by strip from the
// same rows. The matcher needs the picture's rows for every frame; rebuilding that
// signature from pixels each time would cost more than the match itself, and handing
// the canvas buffer to a worker thread would race with the next append.
//
// One canvas is one pixel scale and one width. It is not resizable on purpose.

#include "scroll/scrollmatcher.h"

#include <QImage>

namespace scroll {

class StitchCanvas
{
public:
    // `columns` is the signature sampling width (see MatchParams::columns). The
    // budget is the pixel memory the picture may use; reaching it is not an error,
    // it is the end of the capture.
    StitchCanvas(int width, int columns, qint64 budgetBytes);

    // Starts the picture with `firstFrame` as its only content.
    void reset(const QImage& firstFrame);

    int rows() const { return m_rows; }
    int width() const { return m_width; }
    int columns() const { return m_columns; }
    int maximumRows() const;
    bool atLimit() const { return m_rows >= maximumRows(); }

    // Copies `rows` rows of `frame`, starting at `startRow`, below the last row of
    // the picture. Returns how many rows actually fit: fewer than asked means the
    // budget ran out and the caller should finish with what it has.
    int appendBottom(const QImage& frame, int startRow, int rows);

    // Same, above the first row.
    int prependTop(const QImage& frame, int startRow, int rows);

    // Drops rows from the bottom, and with them their signatures. Only legitimate
    // for the very first frame, whose bottom bar was grabbed before anybody knew it
    // was a bar: those rows are not content, and leaving them in would put every
    // later seam out by the height of the bar.
    int trimBottom(int rows);

    // Same at the top. Also only for a first frame, and it matters more here: a top
    // bar left in the picture is not merely one extra copy - it sits *between* the
    // first frame and everything an upward scroll later prepends above it, so the
    // toolbar ends up in the middle of the long picture, with the rows it was
    // covering missing underneath it.
    int trimTop(int rows);

    // Shallow view of what has been captured, in capture order. Callers that keep
    // it across an append must copy it first - finish() does, once.
    QImage view() const;

    // The picture's rows as grey samples, as an independent image the worker thread
    // can read while the session keeps appending. Empty when there is nothing yet.
    QImage signatureForJob() const;

    // Bytes the buffers currently occupy, for the log.
    qint64 allocatedBytes() const;

private:
    // Makes sure `before` rows fit above the first row and `after` rows below the
    // last, reallocating with headroom on both sides when they do not.
    void ensureRoom(int before, int after);
    void allocate(int capacity, int start);
    int copyIn(const QImage& frame, int startRow, int rows, int at);

    QImage m_pixels;    // width x capacity, RGB32
    QImage m_signature; // columns x capacity, Grayscale8
    int m_width{ 0 };
    int m_columns{ 0 };
    int m_capacity{ 0 };
    int m_start{ 0 };  // row of the buffer that holds picture row 0
    int m_rows{ 0 };
    qint64 m_budget{ 0 };
};

} // namespace scroll
