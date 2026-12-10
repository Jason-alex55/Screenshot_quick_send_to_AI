// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include <QImage>
#include <QPixmap>
#include <QPointer>
#include <QRect>
#include <QWidget>

class QLabel;
class QMoveEvent;
class QScreen;
class QShowEvent;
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
    void showEvent(QShowEvent*) override;
    void moveEvent(QMoveEvent*) override;

    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    bool gestureEvent(QGestureEvent* event);
    bool scrollEvent(QWheelEvent* e);
    void pinchTriggered(QPinchGesture*);
    void closePin();

    // Per-monitor DPI: the window re-renders whenever the monitor that owns it
    // changes density (dragged across monitors, scaling changed in Settings).
    // Ownership is decided by the window body, never by the cursor or by the
    // first pixel: a window straddling the border would flip back and forth.
    QScreen* screenForWindow() const;
    void trackScreen();
    void applyScreenMetrics();
    // Re-applies the size the user gave the pin (m_intendedContent) after the
    // window crossed to a monitor with another scale factor. Windows' suggested
    // rect preserves physical pixels, so the logical size changes by the ratio
    // and the picture came back smaller or letterboxed.
    void reassertContentSize();
    // Diagnostic: dumps every value that decides what the pin paints (window
    // DPR, Qt's DPR, geometry, content/picture sizes, label pixmap) into
    // <AppLocalData>/logs/pin-dpi.log. Only active with AISHOT_PIN_DPI set.
    void logSurfaceState(const char* where) const;

    // Draws the picture for the current monitor density. The source image is
    // kept at full resolution, so every screen gets a native-pixel copy instead
    // of a scaled-up one. The picture is fitted inside the content box keeping
    // its ratio, so a window resized on one axis only gets empty bands on the
    // other one - never a stretched screenshot. `fast` skips the smooth filter
    // (used while an edge is being dragged).
    void renderContent(bool fast = false);
    // Chrome metrics derived from the picture size (relative units), so the
    // buttons keep the same proportion at any zoom level or DPI.
    void updateLayoutMetrics();
    int uiUnit() const;
    void applyZoom();

    // Border strips: the four edges (and the corners they form) resize the
    // window instead of moving it. Only the dragged edge moves; the picture
    // keeps its ratio and is letterboxed inside the box.
    enum ResizeEdge
    {
        ResizeNone = 0,
        ResizeLeft = 1,
        ResizeRight = 2,
        ResizeTop = 4,
        ResizeBottom = 8,
    };
    // Width of the grab band along each border, in window pixels. Wider than
    // the visual padding (m_inset) so the pointer does not have to hunt for a
    // razor-thin edge; `corner` widens the perpendicular half so diagonal
    // grabs are as easy as straight ones.
    int resizeHotZone(bool corner) const;
    int resizeEdgesAt(const QPoint& pos) const;
    void applyResizeCursor(int edges);
    // The soft drop shadow is a graphics effect, i.e. every repaint goes through
    // an offscreen render of the whole window. It is switched off for the length
    // of a drag or a resize and restored afterwards.
    void setShadowEnabled(bool enabled);
    void beginResize(int edges, const QPoint& cursor);
    void updateResize(const QPoint& cursor);
    void finishResize();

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

    // The picture as it is saved/copied/hung on the rope: original pixels, only
    // ever rotated, never zoomed.
    QPixmap m_pixmap;
    // The same pixels without a device pixel ratio, used to render the label at
    // the density of whatever monitor the window is on.
    QImage m_source;
    QLabel* m_label;
    QVBoxLayout* m_layout;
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
    QSize m_restoreContent;

    const bool m_fromRope{ false };
    bool m_dragging{ false };
    QPoint m_dragStartCursor;
    QPoint m_dragStartTopLeft;
    QPoint m_dragGrab;
    int m_dragDistance{ 0 };
    // Where the window would go if the drop is aborted. Applied once at the
    // end: while the ghost card is following the cursor the real window stays
    // put (moving a translucent top-level window at pointer rate made the rest
    // of the screen flicker).
    QPoint m_dragTargetTopLeft;
    bool m_ropeDropReady{ false };

    int m_resizeEdges{ ResizeNone };
    bool m_resizing{ false };
    QPoint m_resizeStartCursor;
    QRect m_resizeStartGeometry;
    int m_resizeStartInset{ 7 };       // padding frozen until the drag ends

    bool m_expanding{ false };
    qreal m_scaleFactor{ 1 };
    qreal m_opacity{ 1 };
    unsigned int m_rotateFactor{ 0 };
    qreal m_currentStepScaleFactor{ 1 };
    qreal m_pinchTotalFactor{ 1 }; // running total of the active pinch gesture

    // Layout, in logical (DPI-independent) pixels.
    QSize m_contentSize;      // the box the picture lives in (window minus padding)
    QSize m_pictureSize;      // fitted picture inside that box (ratio kept)
    // The box the user chose. m_contentSize follows the window and is rewritten
    // by every resizeQt performs, including the one a monitor change triggers;
    // this one only changes when the user resizes, zooms or restores, so it is
    // the size the pin returns to after crossing screens.
    QSize m_intendedContent;
    qreal m_dpr{ 1 };         // density of the monitor that owns the window
    int m_inset{ 7 };         // padding between picture and window edge
    int m_buttonSize{ 22 };
    int m_iconSize{ 0 };      // glyph size inside a button, 0 = not rendered yet
    QPointer<QScreen> m_trackedScreen;
    bool m_screenSignalConnected{ false };
    bool m_dpiGuard{ false }; // a monitor change is being absorbed
    bool m_surfaceNudge{ false }; // the one-pixel resize that rebuilds the surface
    // How many times the size has been re-applied for the current monitor
    // change. Bounded so that a feedback loop can never freeze the UI.
    int m_dpiReasserts{ 0 };

private slots:
    void showContextMenu(const QPoint& pos);
    void copyToClipboard();
    void saveToFile();
};
