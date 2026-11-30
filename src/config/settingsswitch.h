// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot contributors

#pragma once

#include <QCheckBox>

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
    void paintEvent(QPaintEvent* event) override;

private:
    int m_trackWidth = 38;
    int m_trackHeight = 22;
    int m_gap = 10;
};
