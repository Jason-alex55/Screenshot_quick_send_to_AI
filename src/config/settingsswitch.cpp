// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot contributors

#include "settingsswitch.h"
#include "utils/confighandler.h"

#include <QFontMetrics>
#include <QPainter>

namespace {
// Mirrors CaptureButton::foregroundColor(): the main colour is only usable as
// an "on" track when it stands out from a white card, otherwise the contrast
// half of the pair takes over.
QColor trackColor()
{
    ConfigHandler config;
    const QColor main = config.uiColor();
    const QColor contrast = config.contrastUiColor();
    if (!main.isValid()) {
        return QColor(63, 106, 216);
    }
    if (!contrast.isValid()) {
        return main;
    }
    const double luminance = 0.2126 * main.redF() + 0.7152 * main.greenF() +
                             0.0722 * main.blueF();
    const double ratioWithWhite = 1.05 / (luminance + 0.05);
    return ratioWithWhite >= 2.2 ? main : contrast;
}
} // namespace

SettingsSwitch::SettingsSwitch(QWidget* parent)
  : QCheckBox(parent)
{
    setCursor(Qt::PointingHandCursor);
}

SettingsSwitch::SettingsSwitch(const QString& text, QWidget* parent)
  : QCheckBox(text, parent)
{
    setCursor(Qt::PointingHandCursor);
}

QSize SettingsSwitch::sizeHint() const
{
    const QFontMetrics metrics(font());
    const int textWidth =
      text().isEmpty() ? 0 : metrics.horizontalAdvance(text()) + m_gap;
    return QSize(m_trackWidth + textWidth + 2,
                 qMax(m_trackHeight + 8, metrics.height() + 10));
}

QSize SettingsSwitch::minimumSizeHint() const
{
    return sizeHint();
}

void SettingsSwitch::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const bool on = isChecked();
    const bool enabled = isEnabled();

    QColor track = on ? trackColor() : QColor(223, 227, 234);
    if (!enabled) {
        track.setAlpha(110);
    }

    const QRectF pill(0.5,
                      (height() - m_trackHeight) / 2.0,
                      m_trackWidth,
                      m_trackHeight);
    painter.setPen(Qt::NoPen);
    painter.setBrush(track);
    painter.drawRoundedRect(pill, m_trackHeight / 2.0, m_trackHeight / 2.0);

    const qreal knobSize = m_trackHeight - 4;
    const QRectF knob(on ? pill.right() - knobSize - 2 : pill.left() + 2,
                      pill.top() + 2,
                      knobSize,
                      knobSize);
    painter.setBrush(enabled ? QColor(255, 255, 255) : QColor(245, 245, 245));
    painter.drawEllipse(knob);

    if (!text().isEmpty()) {
        const QRect textRect(m_trackWidth + m_gap,
                             0,
                             width() - m_trackWidth - m_gap,
                             height());
        painter.setPen(enabled
                         ? palette().color(QPalette::WindowText)
                         : palette().color(QPalette::Disabled,
                                           QPalette::WindowText));
        painter.drawText(textRect,
                         Qt::AlignVCenter | Qt::AlignLeft,
                         fontMetrics().elidedText(text(),
                                                  Qt::ElideRight,
                                                  textRect.width()));
    }
}
