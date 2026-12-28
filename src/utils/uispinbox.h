// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QSpinBox>

// The native spin box still owns editing, hit testing, keyboard and repeat.
class UiSpinBox final : public QSpinBox
{
public:
    explicit UiSpinBox(QWidget* parent = nullptr);

protected:
    void paintEvent(QPaintEvent* event) override;
};
