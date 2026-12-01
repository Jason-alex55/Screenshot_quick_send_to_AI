// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include "widgets/capture/capturetoolbutton.h"
#include <QColor>
#include <QListWidget>
#include <QPixmap>
#include <QStyleOptionViewItem>

class ButtonListView : public QListWidget
{
public:
    explicit ButtonListView(QWidget* parent = nullptr);

public slots:
    void selectAll();
    void updateComponents();
    // Repaint the row icons after the UI colours changed. updateComponents()
    // only rebuilds rows when the order/ticks differ, so it cannot be reused.
    void refreshIcons();

private slots:
    void reverseItemCheck(QListWidgetItem*);

protected:
    void initButtonList();

    // Rows are reordered by hand instead of using Qt's drag and drop: the user
    // wants to see the rows swap places *while* dragging, which the built-in
    // InternalMove (drop indicator + move on release) does not do.
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    bool viewportEvent(QEvent* event) override;

    // Both the empty slot and the row that follows the cursor are painted here,
    // right after the list itself. An item delegate could not do it: paints that
    // never reached the screen were observed with a delegate override, while the
    // same painter call from paintEvent() works.
    void paintEvent(QPaintEvent* event) override;

    // A row that is selected gets the system highlight colour underneath it and
    // a focus rectangle around it. This list is only ever dragged or ticked, so
    // both are dropped here: they are the only thing that ever painted colour
    // into a row, and after a drop they stayed behind as leftover paint.
    void initViewItemOption(QStyleOptionViewItem* option) const override;

    // Hover is drawn here rather than by the style: the list has no selection
    // and no focus, so Qt's own hover highlight never shows up. The row under
    // the cursor gets a soft tint in the main UI colour instead.
    void paintHover();
    void updateHover(QListWidgetItem* item);

private:
    QList<CaptureTool::Type> m_listButtons;

    // True while the rows are rebuilt/reordered from code, so the change
    // signals do not write the config back.
    bool m_applyingOrder = false;

    // Drag state for the live reordering.
    QListWidgetItem* m_hoverItem = nullptr;
    QColor m_hoverColor;

    QListWidgetItem* m_pressItem = nullptr;
    QPoint m_pressPos;
    Qt::CheckState m_pressState = Qt::Unchecked;
    bool m_dragMoved = false;

    // Live drag: the row under the cursor is painted on top of the list, the
    // slot it came from stays blank, and rows only swap once the cursor has
    // crossed the middle of a neighbour.
    bool m_dragging = false;
    QPixmap m_dragPixmap;
    QPoint m_dragTopLeft;
    QPoint m_grabOffset;

    void beginDrag(const QPoint& pos);
    void updateDrag(const QPoint& pos);
    void relocateRow(const QPoint& pos);
    void endDrag();
    void cancelDrag();
    void paintDragOverlay(QPainter& painter);

    QListWidgetItem* createRow(CaptureTool::Type type, bool checked);
    QList<int> currentRowOrder() const;
    void syncOrderFromView();
    void updateActiveButtons(QListWidgetItem*);
};
