// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QRect>
#include <QWidget>

class QTimer;

// The half second between "accepted" and "hanging on the rope".
//
// The picture lifts off the area the user selected and shrinks into the card it
// is about to become: smootherstep over 0.55 s, a 30 px hop upwards, a rotation
// that ends on the card's own tilt, and the white print border + shadow fading
// in once the flight is a third of the way there. Taken from the reference
// implementation (PicRope's ShotFlight.cs) and re-drawn on Qt.
//
// A separate window on purpose: the capture overlay is a different top-level
// window that is closing at this very moment, and the rope is a 220 px strip at
// the top edge - neither can host a picture flying between them.
class RopeFlight : public QWidget
{
    Q_OBJECT
public:
    static RopeFlight* instance();

    // `from` / `to` are global rects. A null image or rect is a no-op.
    // `hideWhenStarting` is the window the flight takes over from (the pinned
    // window): hiding it in the same call that shows the flight makes the
    // hand-off seamless - the flight's first frame sits exactly on top of it.
    void start(const QImage& image,
               const QRect& from,
               const QRect& to,
               qreal tilt,
               QWidget* hideWhenStarting = nullptr);
    bool isFlying() const { return m_flying; }

signals:
    void finished();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    explicit RopeFlight(QWidget* parent = nullptr);

    QImage m_image;
    QRect m_from;
    QRect m_to;
    // The window only covers the area the picture travels through. A
    // full-screen translucent window made every frame a full-desktop
    // recomposition, which is what read as stutter.
    QRect m_bounds;
    qreal m_tilt = 0.0;
    qreal m_t = 0.0;
    bool m_flying = false;
    QTimer* m_frame = nullptr;
    QElapsedTimer m_clock;
};
