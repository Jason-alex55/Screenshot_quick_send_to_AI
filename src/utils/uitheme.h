// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors


#pragma once

#include <QColor>
#include <QObject>

class QWidget;
class QMenu;
class QVariantAnimation;

// Read-only display colours. Never rewrite a saved colour to improve contrast.
class UiTheme final : public QObject
{
    Q_OBJECT
public:
    static UiTheme& instance();
    static double contrastRatio(QColor a, QColor b);
    static QColor ink(QColor background, QColor preferred = {});
    static QColor toolInk(QColor background, QColor preferred);
    static QColor blend(QColor base, QColor tint, qreal weight);
    static bool animationsEnabled();
    static void transition(QVariantAnimation& motion, qreal from, qreal to,
                           int milliseconds, bool spring = false);

    QColor main, contrast, onMain, onContrast, toolbarInk;
    QColor canvas, panel, hover, border, text, muted, accent, onAccent;
    bool dark = false;
    void bindMenu(QMenu* menu);
    void bindStyle(QWidget* widget, const QString& sheet);

public slots:
    void reload();

signals:
    void changed();

private:
    explicit UiTheme(QObject* parent);
    bool eventFilter(QObject* watched, QEvent* event) override;
    QString menuStyle() const;
};
