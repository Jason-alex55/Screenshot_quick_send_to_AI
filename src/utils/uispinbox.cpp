// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "uispinbox.h"

#include <QCursor>
#include <QStyle>
#include <QPainter>
#include <QStyleOptionSpinBox>

UiSpinBox::UiSpinBox(QWidget* parent)
  : QSpinBox(parent)
{
    setMinimumHeight(32);
    setAttribute(Qt::WA_Hover);
    setMouseTracking(true);
    setStyleSheet(QStringLiteral(
      "QSpinBox { padding-right: 29px; border-radius: 10px; }"
      "QSpinBox QLineEdit { border: none; padding: 0; background: transparent; }"
      "QSpinBox::up-button, QSpinBox::down-button {"
      " subcontrol-origin: border; width: 26px; background: transparent; border: none; }"
      "QSpinBox::up-button { subcontrol-position: top right; }"
      "QSpinBox::down-button { subcontrol-position: bottom right; }"
      "QSpinBox::up-arrow, QSpinBox::down-arrow { image: none; width: 0; height: 0; }"));
}

void UiSpinBox::paintEvent(QPaintEvent* event)
{
    QSpinBox::paintEvent(event);
    QStyleOptionSpinBox opt;
    initStyleOption(&opt);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto ink = opt.palette.color(QPalette::Text);
    for (const auto part : { QStyle::SC_SpinBoxUp, QStyle::SC_SpinBoxDown }) {
        const bool up = part == QStyle::SC_SpinBoxUp;
        const auto hit = style()->subControlRect(QStyle::CC_SpinBox, &opt, part, this);
        const bool enabled = isEnabled() && opt.stepEnabled.testFlag(
          up ? StepUpEnabled : StepDownEnabled);
        const bool hover = enabled && underMouse() && hit.contains(mapFromGlobal(QCursor::pos()));
        const bool pressed = hover && opt.state.testFlag(QStyle::State_Sunken);
        const QRectF cell = QRectF(hit).adjusted(0, up ? 2 : 0.5, -3, up ? -0.5 : -2);
        QColor fill = hover ? opt.palette.highlight().color() : ink;
        fill.setAlpha(pressed ? 95 : hover ? 54 : 16);
        painter.setPen(Qt::NoPen);
        painter.setBrush(fill);
        painter.drawRoundedRect(cell, 6, 6);
        auto color = ink;
        if (!enabled) {
            color.setAlpha(78);
        }
        const QPointF c = cell.center();
        const qreal dy = up ? 1.7 : -1.7;
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(color, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(QPolygonF{ c + QPointF(-3.5, dy), c - QPointF(0, dy),
                                        c + QPointF(3.5, dy) });
    }
}
