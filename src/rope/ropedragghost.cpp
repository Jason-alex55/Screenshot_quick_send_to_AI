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

    QScreen* screen = QGuiApplication::screenAt(cursor);
    if (screen == nullptr) {
        screen = QGuiApplication::primaryScreen();
    }
    if (screen != nullptr) {
        setGeometry(screen->geometry());
    }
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
    if (screen != nullptr && geometry() != screen->geometry()) {
        setGeometry(screen->geometry());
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
    // Repaint only what changed: the old card, the new card and the hint.
    const QRect dirty = m_cardRect.united(next).adjusted(
      -kShadow - 8, -kShadow - 8, kShadow + 8, kShadow + 8 + kHintHeight);
    m_cardRect = next;
    m_ready = ready;
    if (becameReady) {
        // The strip reveals itself right before this call, which puts it on top
        // of everything top-most; the card being dragged has to stay above it.
        raise();
    }
    update(dirty.translated(-geometry().topLeft()));
}

void RopeDragGhost::end()
{
    m_active = false;
    m_ready = false;
    if (isVisible()) {
        hide();
    }
}

void RopeDragGhost::paintEvent(QPaintEvent* event)
{
    if (!m_active || m_image.isNull()) {
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    // Translucent window: clear the dirty area instead of painting on top of
    // the previous frame.
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(event->rect(), Qt::transparent);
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
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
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
        painter.drawImage(target, m_image);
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
