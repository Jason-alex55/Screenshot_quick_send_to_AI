// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QComboBox>
#include <QVariantAnimation>

// Keep Qt's popup, input handling, model and accessibility support.
class UiComboBox final : public QComboBox
{
public:
    explicit UiComboBox(QWidget* parent = nullptr);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    void showPopup() override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent*) override;

private:
    void updatePopup();
    QVariantAnimation m_open;
    bool m_expanded = false;
};
