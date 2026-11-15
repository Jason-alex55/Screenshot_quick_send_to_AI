// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ropeflight.h"

#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kFrameMs = 15;
constexpr qreal kDuration = 0.55;
constexpr qreal kHopPixels = 30.0;
constexpr int kPrintBorder = 6;
// Room around the travel path for the shadow, the rotation and the hop.
constexpr int kBleed = 56;

qreal smootherstep(qreal x)
{
    x = std::clamp(x, 0.0, 1.0);
    return x * x * x * (x * (x * 6.0 - 15.0) + 10.0);
}

qreal lerp(qreal a, qreal b, qreal t)
{
    return a + (b - a) * t;
}
} // namespace

RopeFlight* RopeFlight::instance()
{
    static RopeFlight* window = new RopeFlight();
    return window;
}

RopeFlight::RopeFlight(QWidget* parent)
  : QWidget(parent)
{
    // Click-through, focus-free, top-most: the flight is pure decoration and
    // must never eat the click that follows it.
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint |
                   Qt::WindowStaysOnTopHint | Qt::WindowTransparentForInput |
                   Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);

    m_frame = new QTimer(this);
    m_frame->setTimerType(Qt::PreciseTimer);
    m_frame->setInterval(kFrameMs);
    connect(m_frame, &QTimer::timeout, this, [this]() {
        const qreal dt = std::min<qreal>(0.05, m_clock.elapsed() / 1000.0);
        m_clock.restart();
        m_t = std::min<qreal>(1.0, m_t + dt / kDuration);
        update();
        if (m_t >= 1.0) {
            m_frame->stop();
            m_flying = false;
            m_image = QImage();
            hide();
            emit finished();
        }
    });
}

void RopeFlight::start(const QImage& image,
                       const QRect& from,
                       const QRect& to,
                       qreal tilt,
                       QWidget* hideWhenStarting)
{
    if (image.isNull() || from.isEmpty() || to.isEmpty()) {
        return;
    }
    QScreen* screen = QGuiApplication::screenAt(from.center());
    if (screen == nullptr) {
        screen = QGuiApplication::primaryScreen();
    }
    if (screen == nullptr) {
        return;
    }
    m_image = image;
    m_from = from;
    m_to = to;
    m_tilt = tilt;
    m_t = 0.0;
    m_flying = true;
    m_bounds = from.united(to).adjusted(-kBleed, -kBleed, kBleed, kBleed);
    setGeometry(m_bounds);
    if (!isVisible()) {
        show();
    }
    raise();
    // Paint the first frame synchronously: it is pixel-identical to the window
    // being replaced (same rect, same picture), so hiding that window right
    // after this leaves no gap and no full-size flash.
    repaint();
    if (hideWhenStarting != nullptr) {
        hideWhenStarting->hide();
    }
    m_clock.restart();
    m_frame->start();
    update();}

void RopeFlight::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event)
    if (!m_flying || m_image.isNull() || m_bounds.isEmpty()) {
        return;
    }
    const qreal e = smootherstep(m_t);
    QPainter painter(this);
    // Clear instead of painting over: the window is translucent and has no
    // system background, so a stale frame would otherwise stay behind.
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(rect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    // The picture travels from the selection to the card, hops once on the way
    // and rotates into the card's tilt. Everything is in window coordinates:
    // the window is only as large as the path.
    const QPoint origin = m_bounds.topLeft();
    QRectF target(lerp(m_from.x(), m_to.x(), e) - origin.x(),
                  lerp(m_from.y(), m_to.y(), e) - origin.y(),
                  lerp(m_from.width(), m_to.width(), e),
                  lerp(m_from.height(), m_to.height(), e));
    // The hop must not lift the card off the top of the screen: when the flight
    // starts at the very top edge there is no room above it.
    const qreal lift = std::sin(M_PI * m_t) * kHopPixels;
    target.translate(0.0, -std::min(lift, std::max<qreal>(0.0, target.top())));

    painter.translate(target.center());
    painter.rotate(m_tilt * e);
    target.moveCenter(QPointF(0.0, 0.0));

    // The print border and the shadow only show up once the shrink is under
    // way, so the first frames still look like the live selection.
    const qreal chrome = std::clamp((m_t - 0.3) / 0.35, 0.0, 1.0);
    if (chrome > 0.0) {
        const qreal border = kPrintBorder * chrome;
        for (int i = 4; i >= 1; --i) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, qRound(9.0 * chrome)));
            painter.drawRoundedRect(
              target.adjusted(-border - i, -border - i + 4,
                              border + i, border + i + 4),
              4.0,
              4.0);
        }
        painter.setBrush(QColor(250, 250, 248, qRound(255 * chrome)));
        painter.setPen(Qt::NoPen);
        painter.drawRoundedRect(target.adjusted(-border, -border, border, border),
                                3.0,
                                3.0);
    }

    QPainterPath clip;
    clip.addRoundedRect(target, 2.0, 2.0);
    painter.setClipPath(clip);
    painter.drawImage(target, m_image);
}
