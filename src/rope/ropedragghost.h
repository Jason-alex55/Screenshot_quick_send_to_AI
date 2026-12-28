// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QImage>
#include <QPixmap>
#include <QRect>
#include <QWidget>

// The picture the user is dragging towards the rope.
//
// A pinned window cannot shrink while it is being dragged: the drag runs inside
// the native move loop, which owns the window geometry. So the drag hands its
// picture to this window instead - same size and position on the first frame,
// then it follows the cursor and shrinks as it gets closer to the top edge,
// with a "let go to hang it" hint once it is over the rope.
class RopeDragGhost : public QWidget
{
    Q_OBJECT
public:
    static RopeDragGhost* instance();

    // `startRect` is the global geometry of the window being dragged, so the
    // hand-off is invisible. `grab` is the cursor offset inside that window at
    // the moment of the press - measuring it later would shift every card by
    // however far the cursor travelled before the drag was recognised.
    void begin(const QPixmap& pixmap, const QRect& startRect, const QPoint& grab);
    // `cursor` is global. The card follows it exactly; nothing snaps.
    void updateTo(const QPoint& cursor);
    // Where the card currently is, in global coordinates. This is what the
    // flight lifts off from when the user lets go.
    QRect cardRect() const { return m_cardRect; }
    // Keep the landing frame on screen while PNG encoding completes. A new
    // drag may have taken the preview over by the time the callback runs.
    quint64 holdForSave();
    void finishSave(quint64 generation);
    void end();
    bool isActive() const { return m_active; }
    // True only once the card has reached its smallest size. Letting go before
    // that does nothing: the user has not finished the gesture yet.
    bool canDrop() const { return m_ready; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    explicit RopeDragGhost(QWidget* parent = nullptr);

    QImage m_image;
    // Fitted, screen-density copy of the picture, rebuilt only when the card
    // changes size. Painting straight from m_image resampled a 4K capture on
    // every mouse move.
    QPixmap m_thumb;
    QSize m_thumbSize;
    qreal m_thumbDpr = 0;
    QRect m_startRect;
    QRect m_cardRect;
    QPoint m_grab; // cursor offset inside the card, unscaled
    qreal m_ratio = 1.0;
    bool m_ready = false;
    quint64 m_generation = 0;
    bool m_active = false;
};
