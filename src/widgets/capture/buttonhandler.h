// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include "capturetoolbutton.h"
#include <QObject>
#include <QRegion>
#include <QVector>

class CaptureToolButton;
class QRect;
class GlassSurface;
class ToolbarActivity;
class QPoint;

class ButtonHandler : public QObject
{
    Q_OBJECT
public:
    ButtonHandler(const QVector<CaptureToolButton*>&,
                  QObject* parent = nullptr);
    explicit ButtonHandler(QObject* parent = nullptr);

    bool isVisible() const;
    bool buttonsAreInside() const;
    size_t size() const;

    void setButtons(const QVector<CaptureToolButton*>&,
                    const QPixmap& backdrop = {});
    bool setActivity(const QString& text, bool busy);
    bool contains(const QPoint& p) const;
    QRect screenArea(const QRect& selection) const;
    QRegion toolRegion() const;
    void updateScreenRegions(const QVector<QRect>& rects);
    void updateScreenRegions(const QRect& rect);

public slots:
    void updatePosition(const QRect& selection);
    void hide();
    void show();

private:
    QVector<CaptureToolButton*> m_vectorButtons;
    QVector<QRect> m_screenRegions;
    GlassSurface* m_toolbar = nullptr;
    ToolbarActivity* m_activity = nullptr;
    QRect m_toolRect;
    bool m_buttonsAreInside = false;
};
