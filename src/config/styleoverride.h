// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2020 Jeremy Borgman <borgman.jeremy@pm.me>
//
// Created by jeremy on 9/24/20.

#pragma once

#include <QObject>
#include <QProxyStyle>
#include <QString>

class QPainter;
class QStyleOptionComplex;
class QWidget;

class StyleOverride : public QProxyStyle
{
    Q_OBJECT
public:
    StyleOverride() = default;
    explicit StyleOverride(const QString& baseStyleKey);

    int styleHint(StyleHint hint,
                  const QStyleOption* option = Q_NULLPTR,
                  const QWidget* widget = Q_NULLPTR,
                  QStyleHintReturn* returnData = Q_NULLPTR) const override;

    // Paints the vertical scrollbar handles of the settings window with
    // rounded corners; everything else about the scrollbar stays native.
    void drawComplexControl(ComplexControl control,
                            const QStyleOptionComplex* option,
                            QPainter* painter,
                            const QWidget* widget = Q_NULLPTR) const override;
};
