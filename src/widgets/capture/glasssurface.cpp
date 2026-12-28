// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors


#include "glasssurface.h"
#include "utils/uitheme.h"

#include <QPainter>
#include <QPainterPath>

GlassSurface::GlassSurface(QWidget* parent, Role role)
  : QFrame(parent)
  , m_role(role)
{
    const auto repaint = [this] { update(); };
    connect(&m_arrival, &QVariantAnimation::valueChanged, this, repaint);
    connect(&m_focus, &QVariantAnimation::valueChanged, this, repaint);
    connect(&UiTheme::instance(), &UiTheme::changed, this, repaint);
}

void GlassSurface::setBackdrop(const QPixmap& image)
{
    m_backdrop = image; // Implicitly shared immutable capture, never grab the desktop.
    m_sample = {};
    update();
}

void GlassSurface::showEvent(QShowEvent* event)
{
    QFrame::showEvent(event);
    UiTheme::transition(m_arrival, 0.0, 1.0, 245, true);
}

void GlassSurface::setEmphasis(bool active)
{
    UiTheme::transition(m_focus, m_focus.currentValue().toReal(),
                        active ? 1.0 : 0.0, 175);
}

void GlassSurface::sampleBackdrop()
{
    if (m_backdrop.isNull() || m_sample == geometry()) {
        return;
    }
    m_sample = geometry();
    // Filter only the visible strip. Two scale passes suppress fine detail.
    const auto dpr = m_backdrop.devicePixelRatio();
    const QRectF src(QPointF(pos()) * dpr, QSizeF(size()) * dpr);
    const int pad = 10;
    const auto crop = m_backdrop.copy(src.adjusted(-pad, -pad, pad, pad).toAlignedRect());
    const auto tiny = crop.scaled(qMax(1, width() / 11), qMax(1, height() / 11),
                                  Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    m_frost = tiny.scaled(size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    m_frost.setDevicePixelRatio(1);
}

void GlassSurface::paintEvent(QPaintEvent*)
{
    sampleBackdrop();
    const auto& t = UiTheme::instance();
    const qreal arrival = m_arrival.currentValue().toReal();
    const qreal focus = m_focus.currentValue().toReal();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const bool toolbar = m_role == Role::Toolbar;
    const QRectF bounds(rect());
    const qreal margin = 3.5 + (1 - arrival) * 3.5 - focus * 0.8;
    const QRectF lens = bounds.adjusted(margin, margin, -margin, -margin);
    const qreal radius = qMin(24.0, lens.height() * 0.5);
    QPainterPath shape;
    shape.addRoundedRect(lens, radius, radius);
    p.setBrush(Qt::NoBrush);
    for (int i : { 5, 3, 1 }) {
        p.setPen(QPen(QColor(0, 0, 0, 12 + (5 - i) * 4), i));
        p.drawPath(shape.translated(0, 1));
    }

    p.save();
    p.setClipPath(shape);
    const QColor base = toolbar ? t.main : t.panel;
    p.fillPath(shape, base);
    if (!m_frost.isNull()) {
        constexpr qreal strength = .60; // Preserve the original default finish.
        const qreal amount = strength * (toolbar ? .105 : t.dark ? .265 : .42);
        p.save();
        p.setOpacity(amount);
        p.drawPixmap(0, 0, m_frost);
        // Widen the field of view at the edge of each capsule, keeping
        // the centre stable underneath the glyphs.
        const qreal bend = (1.3 + 2 * arrival + focus) * strength;
        const auto inset = lens.adjusted(2, 2, -2, -2);
        QPainterPath rim = shape;
        rim.addRoundedRect(inset, radius - 2, radius - 2);
        p.setClipPath(rim, Qt::IntersectClip);
        p.setOpacity(amount * .8);
        p.drawPixmap(lens, m_frost, lens.adjusted(-bend, -bend, bend, bend));
        p.restore();
    }
    QLinearGradient light(lens.topLeft(), lens.bottomLeft());
    light.setColorAt(0, QColor(255, 255, 255, t.dark || toolbar ? 34 : 112));
    light.setColorAt(0.38, QColor(255, 255, 255, t.dark || toolbar ? 3 : 24));
    light.setColorAt(0.90, QColor(0, 0, 0, 7));
    light.setColorAt(1, QColor(255, 255, 255, 20));
    p.fillPath(shape, light);
    p.restore();
    QLinearGradient rim(lens.topLeft(), lens.bottomLeft());
    rim.setColorAt(0, QColor(255, 255, 255, t.dark || toolbar ? 148 : 255));
    rim.setColorAt(0.5, QColor(255, 255, 255, t.dark || toolbar ? 30 : 92));
    rim.setColorAt(1, QColor(255, 255, 255, t.dark || toolbar ? 68 : 200));
    p.setPen(QPen(rim, 1));
    p.drawPath(shape);
    if (focus > 0) {
        QColor edge(t.accent);
        edge.setAlphaF(focus);
        p.setPen(QPen(edge, 1.6));
        p.drawPath(shape);
    }
}
