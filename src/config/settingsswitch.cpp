// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot contributors

#include "settingsswitch.h"
#include "utils/uitheme.h"

#include <QFontMetrics>
#include <QPainter>

SettingsSwitch::SettingsSwitch(QWidget* parent)
  : SettingsSwitch(QString(), parent)
{
}

SettingsSwitch::SettingsSwitch(const QString& text, QWidget* parent)
  : QCheckBox(text, parent)
{
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    for (auto* motion : { &m_slide, &m_stretch }) {
        connect(motion, &QVariantAnimation::valueChanged, this, [this] { update(); });
    }
    connect(this, &QCheckBox::toggled, this, [this](bool on) {
        const auto current = m_slide.state() == QAbstractAnimation::Running
                               ? m_slide.currentValue().toReal() : qreal(!on);
        if (isVisible()) {
            UiTheme::transition(m_slide, current, on, 235, true);
        }
    });
    connect(this, &QCheckBox::pressed, this, [this] {
        UiTheme::transition(m_stretch, m_stretch.currentValue().toReal(), 1, 120);
    });
    connect(this, &QCheckBox::released, this, [this] {
        UiTheme::transition(m_stretch, m_stretch.currentValue().toReal(), 0, 185, true);
    });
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

    const auto& theme = UiTheme::instance();
    const qreal position = m_slide.state() == QAbstractAnimation::Running
        ? m_slide.currentValue().toReal() : qreal(on);
    const qreal extra = m_stretch.currentValue().toReal() * 4;
    QColor track = UiTheme::blend(theme.dark ? QColor("#46464A") : QColor("#DADADF"),
                                  theme.accent, qBound(0., position, 1.));
    if (!enabled) {
        track.setAlpha(110);
    }

    const QRectF pill(width() - m_trackWidth - 1.,
                      (height() - m_trackHeight) / 2.0,
                      m_trackWidth,
                      m_trackHeight);
    painter.setPen(hasFocus() ? QPen(theme.text, 1.5) : QPen(Qt::NoPen));
    painter.setBrush(track);
    painter.drawRoundedRect(pill, m_trackHeight / 2.0, m_trackHeight / 2.0);

    const qreal knobSize = m_trackHeight - 5;
    const qreal knobWidth = knobSize + 3.5 + extra;
    const QRectF knob(pill.left() + 2.5 + position * (m_trackWidth - knobWidth - 5),
                      pill.top() + 2.5, knobWidth, knobSize);
    const auto radius = knobSize / 2;
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 32));
    painter.drawRoundedRect(knob.adjusted(-.6, 0, .6, 1.4), radius, radius);
    painter.setBrush(enabled ? QColor(Qt::white) : QColor(255, 255, 255, 172));
    painter.drawRoundedRect(knob, radius, radius);

    if (!text().isEmpty()) {
        const QRect textRect(1,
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
