// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include <QPixmap>
#include <QRect>
#include <QWidget>

class QLabel;
class QVBoxLayout;
class QToolButton;
class QGestureEvent;
class QPinchGesture;
class QResizeEvent;
class QGraphicsDropShadowEffect;

class PinWidget : public QWidget
{
    Q_OBJECT
public:
    // `fromRope` marks a window opened by clicking a card: that picture already
    // hangs on the rope, so dragging this window to the top must not hang it a
    // second time.
    explicit PinWidget(const QPixmap& pixmap,
                       const QRect& geometry,
                       bool fromRope = false,
                       QWidget* parent = nullptr);

    // True when the native window really carries WS_EX_TOPMOST. Diagnostic
    // aid: the pin button icon must never disagree with the actual z-order.
    bool isAlwaysOnTop() const;

protected:
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;
    void resizeEvent(QResizeEvent*) override;

    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    bool gestureEvent(QGestureEvent* event);
    bool scrollEvent(QWheelEvent* e);
    void pinchTriggered(QPinchGesture*);
    void closePin();

    // Window controls drawn on top of the pinned image. The pin toggle sits in
    // the top-left corner (green while the image is always-on-top), the three
    // window buttons in the top-right corner like a normal title bar.
    void createToolButtons();
    void repositionToolButtons();
    void updatePinButton();
    void toggleOnTop();
    // Applies the always-on-top state by changing the native z-order only.
    // Must never go through setWindowFlag(): that recreates the window.
    void applyOnTop(bool onTop);
    void toggleMaximize();
    void applyMaximizedPixmap();

    // Dragging: while the picture is over the top band the window fades out and
    // RopeDragGhost draws the shrinking card, because a window cannot resize
    // itself inside a native move loop. Letting go over the band hangs the
    // picture on the rope.
    void beginDrag(const QPoint& cursor);
    void updateDrag(const QPoint& cursor);
    void finishDrag(const QPoint& cursor);
    void hangOnRopeAt(const QRect& from);
    bool ropeDropAvailable() const;

    void rotateLeft();
    void rotateRight();

    void increaseOpacity();
    void decreaseOpacity();

    QPixmap m_pixmap;
    QVBoxLayout* m_layout;
    QLabel* m_label;
    QGraphicsDropShadowEffect* m_shadowEffect;
    QColor m_baseColor, m_hoverColor;

    QToolButton* m_pinButton{ nullptr };
    QToolButton* m_minButton{ nullptr };
    QToolButton* m_maxButton{ nullptr };
    QToolButton* m_closeButton{ nullptr };
    bool m_onTop{ true };
    bool m_maximized{ false };
    bool m_applyingMaximizedPixmap{ false };
    QRect m_restoreGeometry;
    QPixmap m_preMaximizePixmap;

    const bool m_fromRope{ false };
    bool m_dragging{ false };
    QPoint m_dragStartCursor;
    QPoint m_dragStartTopLeft;
    QPoint m_dragGrab;
    int m_dragDistance{ 0 };
    bool m_ropeDropReady{ false };

    bool m_expanding{ false };
    qreal m_scaleFactor{ 1 };
    qreal m_opacity{ 1 };
    unsigned int m_rotateFactor{ 0 };
    qreal m_currentStepScaleFactor{ 1 };
    bool m_sizeChanged{ false };

private slots:
    void showContextMenu(const QPoint& pos);
    void copyToClipboard();
    void saveToFile();
};
