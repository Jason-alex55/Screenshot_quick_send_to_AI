// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include <QElapsedTimer>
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
#ifdef Q_OS_WIN
    // Per-monitor DPI v2 asks the window what size it wants to become on the
    // monitor it is moving to (WM_GETDPISCALEDSIZE) and then offers a suggested
    // rectangle (WM_DPICHANGED). Answering the first one with the user's own
    // logical size is the only way to have Qt apply a geometry it chose itself:
    // resizing from inside the resize handler instead leaves the backing store
    // at the previous pixel size.
    bool nativeEvent(const QByteArray& eventType,
                     void* message,
                     qintptr* result) override;
#endif

private:
    bool gestureEvent(QGestureEvent* event);
    bool scrollEvent(QWheelEvent* e);
    void pinchTriggered(QPinchGesture*);
    void closePin();

    // Per-monitor DPI: the window re-renders whenever the monitor that owns it
    // changes density (dragged across monitors, scaling changed in Settings).
    // Ownership comes from the native window (Qt/Windows already agree on it),
    // never from the cursor and never from a point that moves while the window
    // is being resized - that is what made a pin straddling the border flip
    // between two densities and lock up.
    QScreen* screenForWindow() const;
    // Bounding rect of every accessible screen, in logical pixels. Used as the
    // limit for zoom/resize so that crossing a border does not suddenly clamp
    // the window to the new monitor's size.
    QRect screenUnion() const;
    void trackScreen();
    void applyScreenMetrics();
    // Applies the logical size the user chose (m_intendedContent) to the window.
    // Idempotent: returning the same geometry is a no-op, so the platform's
    // suggested rectangle for a new monitor is corrected exactly once and can
    // never start a resize/DPI feedback loop. `observed` is the size the resize
    // event announced, which is not always what geometry() already reports.
    void applyIntendedSize(const QSize& observed = QSize());
    // The window size the user's box implies, or an empty size when nothing has
    // been chosen yet.
    QSize intendedWindowSize() const;

    // Diagnostic trace of everything that decides what the user sees: window
    // geometry, client area, label box, the rectangle the picture is drawn in,
    // the pixmap the label holds (and its own DPR), the densities Qt and Windows
    // report, and who last wrote the size. Silent unless AISHOT_PIN_TRACE is
    // set, and it never changes geometry itself.
    void trace(const QString& where) const;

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
    void beginResize(int edges, const QPointF& cursor);
    void updateResize(const QPointF& cursor);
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
    void beginDrag(const QPointF& cursor);
    void updateDrag(const QPointF& cursor);
    void finishDrag(const QPointF& cursor);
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
    bool m_controlsVisible = false;
    bool m_maximized{ false };
    bool m_applyingMaximizedPixmap{ false };
    QRect m_restoreGeometry;
    QSize m_restoreContent;

    const bool m_fromRope{ false };
    bool m_dragging{ false };
    // All gesture positions are logical floating-point coordinates: dragging a
    // window across a border changes the density under it, and rounding every
    // mouse move to integers there accumulates a visible offset. Negative
    // coordinates are normal for monitors left of / above the primary one.
    QPointF m_dragStartCursor;
    QPointF m_dragStartTopLeft;
    QPointF m_dragGrab;
    int m_dragDistance{ 0 };
    // Where the window would go if the drop is aborted. Applied once at the
    // end: while the ghost card is following the cursor the real window stays
    // put (moving a translucent top-level window at pointer rate made the rest
    // of the screen flicker).
    QPointF m_dragTargetTopLeft;
    bool m_ropeDropReady{ false };

    int m_resizeEdges{ ResizeNone };
    bool m_resizing{ false };
    QPointF m_resizeStartCursor;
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
    // Re-entrancy latch for applyIntendedSize(): the resize it performs comes
    // back as a resizeEvent, and without the latch a window manager that
    // refuses the requested size would turn the correction into a loop.
    bool m_fixingSize{ false };
    // Corrections applied in the current burst. A platform that keeps refusing
    // would otherwise ping-pong forever; the count is scoped to a burst (see
    // applyIntendedSize), never to the lifetime of the window, because every
    // monitor crossing legitimately needs a few corrections.
    int m_sizeCorrections{ 0 };
    QElapsedTimer m_lastSizeCorrection;
    // A correction already queued for the next event-loop turn: the resize
    // handler must not resize the window itself (see resizeEvent).
    bool m_sizeFixQueued{ false };
    // Last code path that asked for a window size, for the trace: the trace is
    // only useful if it names the first writer of a wrong size, not just the
    // value.
    const char* m_sizeWriter{ "platform" };

private slots:
    void showContextMenu(const QPoint& pos);
    void copyToClipboard();
    void saveToFile();
};
