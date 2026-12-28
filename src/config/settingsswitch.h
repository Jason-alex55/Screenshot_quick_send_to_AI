// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot contributors

#pragma once

#include <QCheckBox>
#include <QVariantAnimation>

// A QCheckBox that paints itself as a pill switch. It keeps the QCheckBox API
// (text, checked state, clicked/toggled signals) so the settings pages only
// have to change the constructor call, not their logic.
class SettingsSwitch : public QCheckBox
{
    Q_OBJECT
public:
    explicit SettingsSwitch(QWidget* parent = nullptr);
    explicit SettingsSwitch(const QString& text, QWidget* parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    bool hitButton(const QPoint& pos) const override { return rect().contains(pos); }
    void paintEvent(QPaintEvent* event) override;

private:
    QVariantAnimation m_slide, m_stretch;
    int m_trackWidth = 46;
    int m_trackHeight = 26;
    int m_gap = 10;
};
