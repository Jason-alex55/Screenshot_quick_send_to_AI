// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include <QPushButton>

class CaptureButton : public QPushButton
{
    Q_OBJECT

public:
    CaptureButton() = delete;
    CaptureButton(QWidget* parent = nullptr);
    CaptureButton(const QString& text, QWidget* parent = nullptr);
    CaptureButton(const QIcon& icon,
                  const QString& text,
                  QWidget* parent = nullptr);

    static QString globalStyleSheet();

    QString styleSheet() const;

    void setColor(const QColor& c);

protected:
    // Glyph colour for the current fill: the button is filled with either the
    // main UI colour or the contrast colour (active tool), and the glyph takes
    // the other half of the pair. Falls back to white/black while the colours
    // are still unknown.
    QColor foregroundColor() const;

private:
    static QColor m_mainColor;

    void init();
};
