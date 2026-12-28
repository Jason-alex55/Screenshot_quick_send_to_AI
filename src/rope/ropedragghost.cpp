// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ropedragghost.h"

#include <QCursor>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QPaintEvent>
#include <QPainter>
#include <QScreen>

#include <algorithm>

namespace {
// Target width once the card is fully over the rope. Smaller than the card the
// rope draws (that one is around 156 px), so the transition to hanging still
// reads as "it got smaller".
constexpr qreal kGhostWidth = 130.0;
constexpr int kPrintBorder = 6;
constexpr int kShadow = 4;
constexpr int kHintHeight = 30;
// Smallest y the dragged card may reach. 0 means its top edge may sit exactly
// on the screen's top edge - which is where the shrink has to finish.
constexpr int kMinTop = 0;
// The shrink only starts once the picture's top edge is this close to the top
// of the screen. Anything larger felt like "it shrinks before I even move".
constexpr int kShrinkRange = 70;
// Slack around the card inside the ghost window: the stacked shadow plus the
// hint pill hanging under the card.
constexpr int kShadowPad = kShadow + 8;
constexpr int kHintPad = kHintHeight;

// The ghost is only as big as the card it paints, not a full-screen overlay.
// A screen-sized translucent window that repaints at pointer rate forces the
// compositor to re-composite the whole desktop on every mouse move, which is
// what showed up as unrelated parts of the screen flickering.
QRect footprintFor(const QRect& card)
{
    return QRect(card.x() - kShadowPad,
                 card.y() - kShadowPad,
                 card.width() + 2 * kShadowPad,
                 card.height() + 2 * kShadowPad + kHintPad);
}

QString hintText()
{
    return QObject::tr("松手挂在绳上");
}
} // namespace

RopeDragGhost* RopeDragGhost::instance()
{
    static RopeDragGhost* window = new RopeDragGhost();
    return window;
}

RopeDragGhost::RopeDragGhost(QWidget* parent)
  : QWidget(parent)
{
    // Pure decoration: click-through, no focus, always above the desktop it is
    // being dragged across.
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint |
                   Qt::WindowStaysOnTopHint | Qt::WindowTransparentForInput |
                   Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
}

void RopeDragGhost::begin(const QPixmap& pixmap,
                         const QRect& startRect,
                         const QPoint& grab)
{
    if (pixmap.isNull() || startRect.isEmpty()) {
        return;
    }
    ++m_generation;
    m_image = pixmap.toImage();
    m_startRect = startRect;
    m_cardRect = startRect;
    m_ratio = startRect.width() > 0
                ? std::min<qreal>(1.0, kGhostWidth / qreal(startRect.width()))
                : 1.0;
    const QPoint cursor = QCursor::pos();
    m_grab = grab.isNull() ? cursor - startRect.topLeft() : grab;
    m_ready = false;
    m_active = true;
    m_thumb = QPixmap();
    m_thumbSize = QSize();

    setGeometry(footprintFor(startRect));
    if (!isVisible()) {
        show();
    }
    update();
}

void RopeDragGhost::updateTo(const QPoint& cursor)
{
    if (!m_active) {
        return;
    }

    QScreen* screen = QGuiApplication::screenAt(cursor);
    if (screen == nullptr) {
        screen = QGuiApplication::primaryScreen();
    }

    // Depth into the top band: 0 at its bottom edge, 1 at the very top. Scaling
    // with it makes the shrink continuous instead of a jump on entry.
    const QRect area =
      screen != nullptr ? screen->geometry() : QRect(cursor, QSize(1, 1));
    // Depth is measured on the card's own top edge, not on the cursor, and only
    // over the last kShrinkRange pixels: the picture keeps its size while it is
    // being lifted across the desktop and only shrinks as it touches the top.
    const int probeTop = std::max(kMinTop, cursor.y() - m_grab.y());
    const qreal depth = std::clamp(
      (area.top() + kShrinkRange - probeTop) / qreal(kShrinkRange), 0.0, 1.0);
    const qreal scale = 1.0 + (m_ratio - 1.0) * depth;

    const QSize size(qRound(m_startRect.width() * scale),
                     qRound(m_startRect.height() * scale));
    // The card follows the grab point exactly, shrinking around it. No snap to
    // the top edge: the user asked for that and it read as a magnet.
    QPoint topLeft(cursor.x() - qRound(m_grab.x() * scale),
                   cursor.y() - qRound(m_grab.y() * scale));
    topLeft.setY(std::max(kMinTop, topLeft.y()));
    const QRect next(topLeft, size);
    const bool ready = depth >= 1.0;

    if (next == m_cardRect && ready == m_ready) {
        return;
    }
    const bool becameReady = ready && !m_ready;
    m_cardRect = next;
    m_ready = ready;
    if (becameReady) {
        // The strip reveals itself right before this call, which puts it on top
        // of everything top-most; the card being dragged has to stay above it.
        raise();
    }
    // The window tracks the card instead of covering the whole screen, and it
    // is repainted as a whole: it is small, so there is nothing to gain from
    // computing dirty rectangles across frames.
    setGeometry(footprintFor(next));
    update();
}

quint64 RopeDragGhost::holdForSave()
{
    m_active = false;
    m_ready = false;
    return m_generation;
}

void RopeDragGhost::finishSave(quint64 generation)
{
    if (generation == m_generation) {
        end();
    }
}

void RopeDragGhost::end()
{
    m_active = false;
    m_ready = false;
    m_image = QImage();
    m_thumb = QPixmap();
    m_thumbSize = QSize();
    m_thumbDpr = 0;
    if (isVisible()) {
        hide();
    }
}

void RopeDragGhost::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event)
    if (m_image.isNull()) {
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    // Translucent window: clear everything instead of painting on top of the
    // previous frame. The window is exactly the card's footprint, so "all of it"
    // is cheap.
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(rect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

    const QRect card = m_cardRect.translated(-geometry().topLeft());

    // Soft shadow: a few stacked rounded rects read better than one flat
    // outline and cost nothing at this size.
    painter.setPen(Qt::NoPen);
    for (int i = kShadow; i >= 1; --i) {
        painter.setBrush(QColor(0, 0, 0, 14));
        painter.drawRoundedRect(card.adjusted(-i, -i + 1, i, i + 2), 4, 4);
    }

    // The white print border around the picture.
    painter.setBrush(QColor(255, 255, 255, 246));
    painter.drawRoundedRect(card, 3, 3);

    const QRect inner = card.adjusted(
      kPrintBorder, kPrintBorder, -kPrintBorder, -kPrintBorder);
    if (inner.width() > 0 && inner.height() > 0) {
        // Keep the picture's own ratio instead of stretching it into the card.
        // The card is derived from the window, and a window the user resized can
        // be wider than the picture (the pin letterboxes it); filling the card
        // made the image visibly distort the moment a drag started.
        const QSize fitted =
          m_image.size().scaled(inner.size(), Qt::KeepAspectRatio);
        const QRect target(
          inner.topLeft() + QPoint((inner.width() - fitted.width()) / 2,
                                   (inner.height() - fitted.height()) / 2),
          fitted);
        // Resampling a 4K capture on every mouse move is what made the drag
        // stutter; the fitted copy is cached and only rebuilt when the card
        // actually changes size.
        const qreal dpr = devicePixelRatioF();
        if (m_thumbSize != fitted || !qFuzzyCompare(m_thumbDpr, dpr)) {
            const QImage scaled = m_image.scaled(
              QSize(qRound(fitted.width() * dpr),
                    qRound(fitted.height() * dpr)),
              Qt::KeepAspectRatio,
              Qt::SmoothTransformation);
            m_thumb = QPixmap::fromImage(scaled);
            m_thumb.setDevicePixelRatio(dpr);
            m_thumbSize = fitted;
            m_thumbDpr = dpr;
        }
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.drawPixmap(target, m_thumb);
    }

    if (!m_ready) {
        return;
    }

    // "Let go and it hangs": a pill right under the card, where the eye already
    // is while dragging.
    QFont font = painter.font();
    font.setPixelSize(12);
    painter.setFont(font);
    const QFontMetrics metrics(font);
    const QString text = hintText();
    const int textWidth = metrics.horizontalAdvance(text);
    const QRect pill(card.center().x() - (textWidth + 32) / 2,
                     card.bottom() + 12,
                     textWidth + 32,
                     kHintHeight - 4);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(24, 24, 27, 214));
    painter.drawRoundedRect(pill, 13, 13);
    painter.setPen(QColor(255, 255, 255, 235));
    painter.drawText(pill, Qt::AlignCenter, text);
}
