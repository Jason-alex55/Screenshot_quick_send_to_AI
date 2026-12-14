// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "scrollcanvas.h"

#include <QImage>
#include <QString>

#include <algorithm>
#include <cstring>

namespace scroll {

namespace {

// Every reallocation copies the whole picture, so it has to be rare: the buffer
// doubles, and a quarter of the new room is kept above the first row so that a
// stretch of upward scrolling does not force another copy.
constexpr int kMinimumCapacity = 512;

} // namespace

StitchCanvas::StitchCanvas(int width, int columns, qint64 budgetBytes)
  : m_width(qMax(1, width))
  , m_columns(qBound(1, columns, qMax(1, width)))
  , m_budget(qMax<qint64>(budgetBytes, 4LL * 1024 * 1024))
{}

int StitchCanvas::maximumRows() const
{
    return int(std::max<qint64>(1, m_budget / (qint64(m_width) * 4)));
}

qint64 StitchCanvas::allocatedBytes() const
{
    return qint64(m_pixels.sizeInBytes()) + qint64(m_signature.sizeInBytes());
}

void StitchCanvas::reset(const QImage& firstFrame)
{
    m_rows = 0;
    m_start = 0;
    m_capacity = 0;
    m_pixels = QImage();
    m_signature = QImage();
    if (firstFrame.isNull()) {
        return;
    }
    const int rows = qMin(firstFrame.height(), maximumRows());
    // Start with twice the first frame: a session that never scrolls costs one
    // allocation, and a session that does already has room for the next step.
    const int capacity = qBound(rows, rows * 2, qMax(rows, maximumRows()));
    allocate(capacity, 0);
    m_rows = copyIn(firstFrame, 0, rows, 0);
}

void StitchCanvas::allocate(int capacity, int start)
{
    capacity = qMax(1, capacity);
    start = qBound(0, start, capacity - 1);
    QImage pixels(m_width, capacity, QImage::Format_RGB32);
    QImage signature(m_columns, capacity, QImage::Format_Grayscale8);
    if (pixels.isNull() || signature.isNull()) {
        return;
    }
    if (!m_pixels.isNull() && m_rows > 0) {
        for (int i = 0; i < m_rows; ++i) {
            std::memcpy(pixels.scanLine(start + i),
                        m_pixels.constScanLine(m_start + i),
                        qsizetype(m_width) * 4);
            std::memcpy(signature.scanLine(start + i),
                        m_signature.constScanLine(m_start + i),
                        m_columns);
        }
    }
    m_pixels = pixels;
    m_signature = signature;
    m_capacity = capacity;
    m_start = start;
}

void StitchCanvas::ensureRoom(int before, int after)
{
    before = qMax(0, before);
    after = qMax(0, after);
    if (m_pixels.isNull()) {
        allocate(qBound(1, before + after, qMax(1, maximumRows())), before);
        return;
    }
    if (m_start >= before && m_start + m_rows + after <= m_capacity) {
        return;
    }
    const int needed = before + m_rows + after;
    int capacity = qMin(maximumRows(), qMax(needed * 2, kMinimumCapacity));
    if (capacity < needed) {
        capacity = needed;
    }
    int start = before + (capacity - needed) / 4;
    if (start < before || start + m_rows + after > capacity) {
        start = before;
    }
    allocate(capacity, start);
}

int StitchCanvas::copyIn(const QImage& frame, int startRow, int rows, int at)
{
    if (m_pixels.isNull() || frame.isNull() || rows <= 0) {
        return 0;
    }
    const QImage source =
      frame.format() == QImage::Format_RGB32 ? frame
                                             : frame.convertToFormat(QImage::Format_RGB32);
    const int availableRows = qMin(source.height() - startRow, rows);
    const int bytes = m_width * 4;
    int copied = 0;
    for (int i = 0; i < availableRows; ++i) {
        const int target = at + i;
        if (target < 0 || target >= m_capacity) {
            break;
        }
        std::memcpy(m_pixels.scanLine(target),
                    source.constScanLine(startRow + i),
                    bytes);
        sampleRowSignature(source, startRow + i, m_columns, m_signature.scanLine(target));
        ++copied;
    }
    return copied;
}

int StitchCanvas::appendBottom(const QImage& frame, int startRow, int rows)
{
    if (frame.isNull() || rows <= 0) {
        return 0;
    }
    rows = qMin(rows, qMax(0, frame.height() - qMax(0, startRow)));
    rows = qMin(rows, maximumRows() - m_rows);
    if (rows <= 0) {
        return 0;
    }
    ensureRoom(0, rows);
    const int written = copyIn(frame, startRow, rows, m_start + m_rows);
    m_rows += written;
    return written;
}

int StitchCanvas::prependTop(const QImage& frame, int startRow, int rows)
{
    if (frame.isNull() || rows <= 0) {
        return 0;
    }
    rows = qMin(rows, qMax(0, frame.height() - qMax(0, startRow)));
    rows = qMin(rows, maximumRows() - m_rows);
    if (rows <= 0) {
        return 0;
    }
    ensureRoom(rows, 0);
    const int written = copyIn(frame, startRow, rows, m_start - rows);
    m_start -= written;
    m_rows += written;
    return written;
}

int StitchCanvas::trimBottom(int rows)
{
    const int dropped = qBound(0, rows, m_rows - 1);
    m_rows -= dropped;
    return dropped;
}

int StitchCanvas::trimTop(int rows)
{
    // Moving the start pointer is the whole operation: the signature lives in the
    // same buffer at the same offsets, so it follows without being touched, and the
    // rows above stay allocated for the next prepend.
    const int dropped = qBound(0, rows, m_rows - 1);
    m_start += dropped;
    m_rows -= dropped;
    return dropped;
}

QImage StitchCanvas::view() const
{
    if (m_pixels.isNull() || m_rows <= 0) {
        return QImage();
    }
    return QImage(m_pixels.constBits() +
                    qsizetype(m_start) * m_pixels.bytesPerLine(),
                  m_width,
                  m_rows,
                  m_pixels.bytesPerLine(),
                  QImage::Format_RGB32);
}

QImage StitchCanvas::signatureForJob() const
{
    if (m_signature.isNull() || m_rows <= 0) {
        return QImage();
    }
    return m_signature.copy(0, m_start, m_columns, m_rows);
}

} // namespace scroll
