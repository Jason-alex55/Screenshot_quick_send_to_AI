// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "pinwidget.h"
#include "core/qguiappcurrentscreen.h"
#include "rope/ropedragghost.h"
#include "rope/ropestore.h"
#include "rope/ropewindow.h"
#include "utils/confighandler.h"
#include "utils/globalvalues.h"
#include "utils/pathinfo.h"
#include "utils/screenshotsaver.h"

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif

#include <QGraphicsDropShadowEffect>
#include <QGraphicsOpacityEffect>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPinchGesture>
#include <QResizeEvent>
#include <QScreen>
#include <QTimer>
#include <QShortcut>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <QWindow>

namespace {
constexpr int MARGIN = 7;
constexpr int BLUR_RADIUS = 2 * MARGIN;
constexpr qreal STEP = 0.03;
constexpr qreal MIN_SIZE = 100.0;

constexpr int kButtonSize = 22;
constexpr int kButtonGap = 2;

// Hairline drawn around the capture. A frameless window with a soft drop
// shadow is indistinguishable from the desktop behind it when the screenshot
// is mostly one color, so the pinned image gets a hard black edge.
constexpr int kBorderWidth = 1;

// Small white glyphs, drawn by hand: the pinned image can be any color, so a
// fixed monochrome glyph on a translucent dark chip is the only predictable
// option (QStyle title-bar icons follow the palette and disappear on light
// screenshots).
QPixmap glyphPixmap(int kind)
{
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(Qt::white, 1.6);
    pen.setCapStyle(Qt::RoundCap);
    painter.setPen(pen);
    switch (kind) {
        case 0: // minimize
            painter.drawLine(QPointF(3.5, 11.5), QPointF(12.5, 11.5));
            break;
        case 1: // maximize
            painter.drawRect(QRectF(4, 4, 8, 8));
            break;
        case 2: // restore
            painter.drawRect(QRectF(3.5, 5.5, 6.5, 6.5));
            painter.drawRect(QRectF(6, 3.5, 6.5, 6.5));
            break;
        default: // close
            painter.drawLine(QPointF(4.5, 4.5), QPointF(11.5, 11.5));
            painter.drawLine(QPointF(11.5, 4.5), QPointF(4.5, 11.5));
            break;
    }
    return pixmap;
}

// The original pin artwork, tinted green while the window is always-on-top.
QPixmap pinPixmap(bool onTop)
{
    QPixmap pixmap =
      QIcon(PathInfo::whiteIconPath() + QStringLiteral("pin.svg"))
        .pixmap(16, 16);
    if (pixmap.isNull()) {
        pixmap = QPixmap(16, 16);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.drawEllipse(QRectF(3, 3, 10, 10));
    }
    QPainter painter(&pixmap);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pixmap.rect(),
                     onTop ? QColor(0x35, 0xc7, 0x59) : QColor(Qt::white));
    return pixmap;
}
} // namespace

PinWidget::PinWidget(const QPixmap& pixmap,
                     const QRect& geometry,
                     bool fromRope,
                     QWidget* parent)
  : QWidget(parent)
  , m_pixmap(pixmap)
  , m_layout(new QVBoxLayout(this))
  , m_label(new QLabel())
  , m_shadowEffect(new QGraphicsDropShadowEffect(this))
  , m_fromRope(fromRope)
{
    setWindowIcon(QIcon(GlobalValues::iconPath()));
    // A real top-level window rather than Qt::Dialog: minimizing must leave a
    // taskbar entry behind, otherwise the pin is gone for good.
    //
    // On Windows the always-on-top state is NOT a Qt flag: toggling
    // Qt::WindowStaysOnTopHint recreates the HWND (Qt destroys and re-creates
    // the native window), which left the pin minimized and impossible to
    // restore. The z-order is changed in place by applyOnTop() instead.
#ifdef Q_OS_WIN
    setWindowFlags(Qt::FramelessWindowHint | Qt::Window);
#else
    setWindowFlags(Qt::WindowStaysOnTopHint | Qt::FramelessWindowHint |
                   Qt::Window);
#endif
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("Pinned image"));
    ConfigHandler conf;
    m_baseColor = conf.uiColor();
    m_hoverColor = conf.contrastUiColor();
    QString closePinnedCaptureShortcut =
      conf.shortcut("TYPE_CLOSE_ACTIVE_PIN_WINDOW");
    m_layout->setContentsMargins(MARGIN, MARGIN, MARGIN, MARGIN);

    m_shadowEffect->setColor(m_baseColor);
    m_shadowEffect->setBlurRadius(BLUR_RADIUS);
    m_shadowEffect->setOffset(0, 0);
    setGraphicsEffect(m_shadowEffect);
    setWindowOpacity(m_opacity);

    m_label->setPixmap(m_pixmap);
    m_layout->addWidget(m_label);

    new QShortcut(
      QKeySequence(closePinnedCaptureShortcut), this, SLOT(close()));
    new QShortcut(Qt::Key_Escape, this, SLOT(close()));

    qreal devicePixelRatio = 1;
    QScreen* currentScreen = QGuiAppCurrentScreen().currentScreen();
    if (currentScreen != nullptr) {
        devicePixelRatio = currentScreen->devicePixelRatio();
    }

    const int margin =
      static_cast<int>(static_cast<double>(MARGIN) * devicePixelRatio);
    QRect adjusted_pos = geometry + QMargins(margin, margin, margin, margin);
    setGeometry(adjusted_pos);

    if (currentScreen != nullptr) {
        QPoint topLeft = currentScreen->geometry().topLeft();
        adjusted_pos.setX((adjusted_pos.x() - topLeft.x()) / devicePixelRatio +
                          topLeft.x());

        adjusted_pos.setY((adjusted_pos.y() - topLeft.y()) / devicePixelRatio +
                          topLeft.y());
        adjusted_pos.setWidth(adjusted_pos.size().width() / devicePixelRatio);
        adjusted_pos.setHeight(adjusted_pos.size().height() / devicePixelRatio);
        resize(0, 0);
        move(adjusted_pos.x(), adjusted_pos.y());
    }

#ifdef Q_OS_WIN
    // Create the native window now and mark it top-most as a z-order bit, so
    // the first show() already has the correct behaviour and no Qt flag has
    // to be touched later.
    applyOnTop(m_onTop);
#endif

    grabGesture(Qt::PinchGesture);

    this->setContextMenuPolicy(Qt::CustomContextMenu);

    connect(this,
            &QWidget::customContextMenuRequested,
            this,
            &PinWidget::showContextMenu);

    createToolButtons();
    repositionToolButtons();
}

void PinWidget::createToolButtons()
{
    auto makeButton = [this](const QPixmap& pixmap, const QString& tip) {
        auto* button = new QToolButton(this);
        button->setIcon(QIcon(pixmap));
        button->setIconSize(QSize(16, 16));
        button->setFixedSize(kButtonSize, kButtonSize);
        button->setToolTip(tip);
        button->setCursor(Qt::ArrowCursor);
        button->setFocusPolicy(Qt::NoFocus);
        button->setAutoRaise(true);
        button->setStyleSheet(QStringLiteral(
          "QToolButton { border: none; border-radius: 4px;"
          " background: rgba(0, 0, 0, 150); }"
          "QToolButton:hover { background: rgba(0, 0, 0, 210); }"
          "QToolButton:pressed { background: rgba(255, 255, 255, 60); }"));
        button->raise();
        return button;
    };

    // Pin toggle in the top-left corner, window buttons top-right (title-bar
    // convention). Both rows are always visible: the user should not have to
    // discover them by hovering.
    m_pinButton = makeButton(pinPixmap(m_onTop), QString());
    m_minButton = makeButton(glyphPixmap(0), tr("Minimize"));
    m_maxButton = makeButton(glyphPixmap(1), tr("Maximize"));
    m_closeButton = makeButton(glyphPixmap(3), tr("Close"));
    // Object names: stable handles for the pin diagnostic and for anyone
    // reading the widget tree (tooltips are translated).
    m_pinButton->setObjectName(QStringLiteral("pinButton"));
    m_minButton->setObjectName(QStringLiteral("minButton"));
    m_maxButton->setObjectName(QStringLiteral("maxButton"));
    m_closeButton->setObjectName(QStringLiteral("closeButton"));
    updatePinButton();

    connect(m_pinButton, &QToolButton::clicked, this, &PinWidget::toggleOnTop);
    connect(
      m_minButton, &QToolButton::clicked, this, &QWidget::showMinimized);
    connect(
      m_maxButton, &QToolButton::clicked, this, &PinWidget::toggleMaximize);
    connect(m_closeButton, &QToolButton::clicked, this, &QWidget::close);
}

void PinWidget::repositionToolButtons()
{
    if (m_pinButton == nullptr) {
        return;
    }
    const int inset = MARGIN + 2;
    const int needed =
      inset * 2 + 4 * kButtonSize + 3 * kButtonGap;
    // A tiny pinned image cannot host four buttons without covering all of it.
    const bool room = width() >= needed && height() >= kButtonSize + inset * 2;
    for (QToolButton* button :
         { m_pinButton, m_minButton, m_maxButton, m_closeButton }) {
        button->setVisible(room);
    }
    if (!room) {
        return;
    }
    m_pinButton->move(inset, inset);
    int x = width() - inset - kButtonSize;
    m_closeButton->move(x, inset);
    x -= kButtonSize + kButtonGap;
    m_maxButton->move(x, inset);
    x -= kButtonSize + kButtonGap;
    m_minButton->move(x, inset);
    for (QToolButton* button :
         { m_pinButton, m_minButton, m_maxButton, m_closeButton }) {
        button->raise();
    }
}

void PinWidget::updatePinButton()
{
    if (m_pinButton == nullptr) {
        return;
    }
    m_pinButton->setIcon(QIcon(pinPixmap(m_onTop)));
    m_pinButton->setToolTip(m_onTop ? tr("Always on top: on")
                                    : tr("Always on top: off"));
}

void PinWidget::toggleOnTop()
{
    m_onTop = !m_onTop;
    applyOnTop(m_onTop);
    if (m_onTop) {
        // Turning top-most back on should put the pin above everything at
        // once, not only after the next click on it.
        raise();
    }
    updatePinButton();
}

void PinWidget::applyOnTop(bool onTop)
{
#ifdef Q_OS_WIN
    const HWND handle = reinterpret_cast<HWND>(winId());
    if (handle == nullptr) {
        return;
    }
    // HWND_NOTOPMOST does not hide or minimize anything: the pin stays where
    // it is and simply sinks behind the next window the user activates.
    SetWindowPos(handle,
                 onTop ? HWND_TOPMOST : HWND_NOTOPMOST,
                 0,
                 0,
                 0,
                 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
#else
    setWindowFlag(Qt::WindowStaysOnTopHint, onTop);
    show();
#endif
}

bool PinWidget::isAlwaysOnTop() const
{
#ifdef Q_OS_WIN
    auto* self = const_cast<PinWidget*>(this);
    const HWND handle = reinterpret_cast<HWND>(self->winId());
    if (handle == nullptr) {
        return false;
    }
    return (GetWindowLongPtr(handle, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
#else
    return m_onTop;
#endif
}

void PinWidget::toggleMaximize()
{
    if (!m_maximized) {
        m_restoreGeometry = geometry();
        m_preMaximizePixmap = m_label->pixmap(Qt::ReturnByValue);
        m_maximized = true;
        QScreen* screen = QGuiAppCurrentScreen().currentScreen();
        const QRect target =
          screen != nullptr ? screen->availableGeometry()
                            : QRect(QPoint(0, 0), QSize(1280, 720));
        setGeometry(target);
        applyMaximizedPixmap();
        m_maxButton->setIcon(QIcon(glyphPixmap(2)));
        m_maxButton->setToolTip(tr("Restore"));
    } else {
        m_maximized = false;
        if (!m_preMaximizePixmap.isNull()) {
            m_label->setPixmap(m_preMaximizePixmap);
        }
        // The layout still carries the maximized minimum size at this point
        // (a QLabel's minimum is its pixmap). Recompute it, otherwise
        // setGeometry() is clamped and the pin stays screen-sized.
        m_layout->invalidate();
        m_layout->activate();
        setGeometry(m_restoreGeometry);
        m_maxButton->setIcon(QIcon(glyphPixmap(1)));
        m_maxButton->setToolTip(tr("Maximize"));
    }
    repositionToolButtons();
}

void PinWidget::applyMaximizedPixmap()
{
    if (m_label == nullptr || m_applyingMaximizedPixmap) {
        return;
    }
    m_applyingMaximizedPixmap = true;
    const QSize available = size() - QSize(2 * MARGIN, 2 * MARGIN);
    if (available.width() > 0 && available.height() > 0) {
        m_label->setAlignment(Qt::AlignCenter);
        m_label->setPixmap(m_pixmap.scaled(available,
                                           Qt::KeepAspectRatio,
                                           Qt::SmoothTransformation));
    }
    m_applyingMaximizedPixmap = false;
}

void PinWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (m_maximized) {
        applyMaximizedPixmap();
    }
    repositionToolButtons();
}

void PinWidget::closePin()
{
    update();
    close();
}
bool PinWidget::scrollEvent(QWheelEvent* event)
{
    const auto phase = event->phase();
    if (phase == Qt::ScrollPhase::ScrollUpdate
#if defined(Q_OS_UNIX) || defined(Q_OS_WINDOWS)
        || phase == Qt::ScrollPhase::NoScrollPhase
#endif
    ) {
        const auto angle = event->angleDelta();
        if (angle.y() == 0) {
            return true;
        }
        m_currentStepScaleFactor = angle.y() > 0
                                     ? m_currentStepScaleFactor + STEP
                                     : m_currentStepScaleFactor - STEP;
        m_expanding = m_currentStepScaleFactor >= 1.0;
    }
#if defined(Q_OS_MACOS)
    // ScrollEnd is currently supported only on Mac OSX
    if (phase == Qt::ScrollPhase::ScrollEnd) {
#else
    else {
#endif
        m_scaleFactor *= m_currentStepScaleFactor;
        m_currentStepScaleFactor = 1.0;
        m_expanding = false;
    }

    m_sizeChanged = true;
    update();
    return true;
}

void PinWidget::enterEvent(QEnterEvent*)
{
    m_shadowEffect->setColor(m_hoverColor);
}

void PinWidget::leaveEvent(QEvent*)
{
    m_shadowEffect->setColor(m_baseColor);
}

void PinWidget::mousePressEvent(QMouseEvent* e)
{
    // Deliberately not QWindow::startSystemMove(): the native move loop owns
    // the window geometry for as long as the button is down, and the picture
    // has to shrink while it is being dragged. Moving the window by hand keeps
    // that possible.
    if (e->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(e);
        return;
    }
    if (m_maximized) {
        // Shrinking a maximized pin makes no sense; keep the native behaviour.
        if (QWindow* window = windowHandle(); window != nullptr) {
            window->startSystemMove();
            return;
        }
        QWidget::mousePressEvent(e);
        return;
    }
    raise();
    activateWindow();
    beginDrag(e->globalPosition().toPoint());
    e->accept();
}

void PinWidget::mouseMoveEvent(QMouseEvent* e)
{
    if (!m_dragging) {
        return;
    }
    updateDrag(e->globalPosition().toPoint());
    e->accept();
}

void PinWidget::mouseReleaseEvent(QMouseEvent* e)
{
    if (!m_dragging) {
        QWidget::mouseReleaseEvent(e);
        return;
    }
    finishDrag(e->globalPosition().toPoint());
    e->accept();
}

bool PinWidget::ropeDropAvailable() const
{
    return !m_fromRope && RopeWindow::instance()->isEnabled();
}

void PinWidget::beginDrag(const QPoint& cursor)
{
    if (!m_fromRope && !RopeWindow::instance()->isEnabled() &&
        ConfigHandler().ropeEnabled()) {
        // Switched on in Settings but the strip was never built in this
        // process: build it now, otherwise the drag has nowhere to land.
        RopeWindow::instance()->applySettings();
    }
    m_dragging = true;
    m_dragDistance = 0;
    m_ropeDropReady = false;
    m_dragStartCursor = cursor;
    m_dragStartTopLeft = frameGeometry().topLeft();
    m_dragGrab = cursor - m_dragStartTopLeft;
}

void PinWidget::updateDrag(const QPoint& cursor)
{
    const QPoint delta = cursor - m_dragStartCursor;
    m_dragDistance =
      std::max(m_dragDistance, std::abs(delta.x()) + std::abs(delta.y()));
    if (m_dragDistance < 4) {
        return; // a click, not a drag
    }

    if (!ropeDropAvailable()) {
        move(m_dragStartTopLeft + delta);
        return;
    }

    RopeDragGhost* ghost = RopeDragGhost::instance();
    if (!ghost->isActive()) {
        ghost->begin(m_pixmap, frameGeometry(), m_dragGrab);
        // Fade out instead of hide(): a hidden window loses the implicit mouse
        // grab and the drag would stop right there.
        setWindowOpacity(0.0);
    }
    QPoint target = m_dragStartTopLeft + (cursor - m_dragStartCursor);
    if (QScreen* screen = QGuiApplication::screenAt(cursor);
        screen != nullptr) {
        const QRect area = screen->geometry();
        const int keep = 120;
        target.setX(std::clamp(
          target.x(), area.left() - width() + keep, area.right() - keep));
        target.setY(std::clamp(
          target.y(), area.top() - height() + keep, area.bottom() - keep));
    }
    move(target);

    // Over the band when the cursor is up there, or when the top edge of the
    // picture itself has been dragged onto the rope - grabbing a tall capture
    // by its middle never brings the cursor close to the top edge.
    const QRect frame = frameGeometry();
    const QPoint topEdge(frame.center().x(), frame.top());
    const bool nearTop = RopeWindow::instance()->acceptsDrop(cursor) ||
                         RopeWindow::instance()->acceptsDrop(topEdge);
    if (nearTop && !m_ropeDropReady) {
        // Only on entry: reveal() re-lays out the row and restarts the spring,
        // which is not something to do on every mouse move.
        RopeWindow::instance()->reveal(true, false, 2000);
    }
    m_ropeDropReady = nearTop;
    ghost->updateTo(cursor);
}

void PinWidget::finishDrag(const QPoint& cursor)
{
    Q_UNUSED(cursor)
    m_dragging = false;
    m_ropeDropReady = false;

    RopeDragGhost* ghost = RopeDragGhost::instance();
    if (!ghost->isActive()) {
        return; // never left the "click" state
    }
    const QRect card = ghost->cardRect();
    // Only a fully shrunk card may be dropped: half a gesture just leaves the
    // picture where it was.
    const bool hang = ghost->canDrop();

    if (hang) {
        // Do NOT fade this window back in. The flight starts from the shrunken
        // rect and paints its first frame before this window is hidden, so the
        // hand-off is invisible. Restoring the opacity first would flash the
        // picture at full size for a frame right before it shrinks again - that
        // is exactly what the user saw.
        hangOnRopeAt(card);
        ghost->end();
        return;
    }

    // Aborted: put the picture back and let the window be usable again.
    ghost->end();
    setWindowOpacity(m_opacity);
}

void PinWidget::hangOnRopeAt(const QRect& from)
{
    const QString id = RopeStore::instance().addImage(m_pixmap.toImage());
    if (id.isEmpty()) {
        // Nothing was hung, so the window has to become visible again.
        setWindowOpacity(m_opacity);
        return;
    }
    if (!RopeWindow::instance()->isEnabled() &&
        !RopeWindow::instance()->applySettings()) {
        setWindowOpacity(m_opacity);
        return;
    }
    // landNewShot() hides this window on the flight's first frame, so the
    // picture appears to shrink straight out of the pinned window.
    RopeWindow::instance()->landNewShot(id, from, this);
    QTimer::singleShot(700, this, [this]() { close(); });
}

void PinWidget::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_0) {
        m_opacity = 1.0;
    } else if (event->key() == Qt::Key_9) {
        m_opacity = 0.9;
    } else if (event->key() == Qt::Key_8) {
        m_opacity = 0.8;
    } else if (event->key() == Qt::Key_7) {
        m_opacity = 0.7;
    } else if (event->key() == Qt::Key_6) {
        m_opacity = 0.6;
    } else if (event->key() == Qt::Key_5) {
        m_opacity = 0.5;
    } else if (event->key() == Qt::Key_4) {
        m_opacity = 0.4;
    } else if (event->key() == Qt::Key_3) {
        m_opacity = 0.3;
    } else if (event->key() == Qt::Key_2) {
        m_opacity = 0.2;
    } else if (event->key() == Qt::Key_1) {
        m_opacity = 0.1;
    }

    setWindowOpacity(m_opacity);
}
bool PinWidget::gestureEvent(QGestureEvent* event)
{
    if (QGesture* pinch = event->gesture(Qt::PinchGesture)) {
        pinchTriggered(static_cast<QPinchGesture*>(pinch));
    }
    return true;
}

void PinWidget::rotateLeft()
{
    m_sizeChanged = true;

    auto rotateTransform = QTransform().rotate(270);
    m_pixmap = m_pixmap.transformed(rotateTransform);
}

void PinWidget::rotateRight()
{
    m_sizeChanged = true;

    auto rotateTransform = QTransform().rotate(90);
    m_pixmap = m_pixmap.transformed(rotateTransform);
}

void PinWidget::increaseOpacity()
{
    m_opacity += 0.1;
    if (m_opacity > 1.0) {
        m_opacity = 1.0;
    }
    setWindowOpacity(m_opacity);
}

void PinWidget::decreaseOpacity()
{
    m_opacity -= 0.1;
    if (m_opacity < 0.0) {
        m_opacity = 0.0;
    }

    setWindowOpacity(m_opacity);
}

bool PinWidget::event(QEvent* event)
{
    if (event->type() == QEvent::Gesture) {
        return gestureEvent(static_cast<QGestureEvent*>(event));
    } else if (event->type() == QEvent::Wheel) {
        // While maximized the pixmap is fitted to the screen; wheel zooming
        // would fight the fitting. Restore first.
        if (m_maximized) {
            return true;
        }
        return scrollEvent(static_cast<QWheelEvent*>(event));
    }
    return QWidget::event(event);
}

void PinWidget::paintEvent(QPaintEvent* event)
{
    if (m_sizeChanged) {
        const auto aspectRatio =
          m_expanding ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio;
        const auto transformType = ConfigHandler().antialiasingPinZoom()
                                     ? Qt::SmoothTransformation
                                     : Qt::FastTransformation;
        const qreal iw = m_pixmap.width();
        const qreal ih = m_pixmap.height();
        const qreal nw = qBound(MIN_SIZE,
                                iw * m_currentStepScaleFactor * m_scaleFactor,
                                static_cast<qreal>(maximumWidth()));
        const qreal nh = qBound(MIN_SIZE,
                                ih * m_currentStepScaleFactor * m_scaleFactor,
                                static_cast<qreal>(maximumHeight()));

        const QPixmap pix = m_pixmap.scaled(nw, nh, aspectRatio, transformType);

        m_label->setPixmap(pix);
        adjustSize();
        m_sizeChanged = false;
    }

    // Hard black hairline hugging the capture, drawn in the margin just
    // outside the label (the label is a child widget and paints over anything
    // inside its own rect). The frameless window plus a soft drop shadow is
    // not enough to read as an edge: a screenshot of a white page pinned on a
    // white background looks like part of the desktop.
    if (m_label != nullptr && !m_label->size().isEmpty()) {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(Qt::black, kBorderWidth));
        // Four explicit lines instead of drawRect(): drawRect() grows the
        // outline by a pixel, which put the right/bottom edge one pixel
        // further out than the left/top one.
        const QRect g = m_label->geometry();
        const int left = g.left() - kBorderWidth;
        const int right = g.right() + kBorderWidth;
        const int top = g.top() - kBorderWidth;
        const int bottom = g.bottom() + kBorderWidth;
        painter.drawLine(left, top, right, top);
        painter.drawLine(left, bottom, right, bottom);
        painter.drawLine(left, top, left, bottom);
        painter.drawLine(right, top, right, bottom);
    }
}

void PinWidget::pinchTriggered(QPinchGesture* gesture)
{
    const QPinchGesture::ChangeFlags changeFlags = gesture->changeFlags();
    if (changeFlags & QPinchGesture::ScaleFactorChanged) {
        m_currentStepScaleFactor = gesture->totalScaleFactor();
        m_expanding = m_currentStepScaleFactor > gesture->lastScaleFactor();
    }
    if (gesture->state() == Qt::GestureFinished) {
        m_scaleFactor *= m_currentStepScaleFactor;
        m_currentStepScaleFactor = 1;
        m_expanding = false;
    }
    m_sizeChanged = true;
    update();
}

void PinWidget::showContextMenu(const QPoint& pos)
{
    QMenu contextMenu(tr("Context menu"), this);

    QAction copyToClipboardAction(tr("Copy to clipboard"), this);
    connect(&copyToClipboardAction,
            &QAction::triggered,
            this,
            &PinWidget::copyToClipboard);
    contextMenu.addAction(&copyToClipboardAction);

    QAction saveToFileAction(tr("Save to file"), this);
    connect(
      &saveToFileAction, &QAction::triggered, this, &PinWidget::saveToFile);
    contextMenu.addAction(&saveToFileAction);

    contextMenu.addSeparator();

    QAction rotateRightAction(tr("Rotate Right"), this);
    connect(
      &rotateRightAction, &QAction::triggered, this, &PinWidget::rotateRight);
    contextMenu.addAction(&rotateRightAction);

    QAction rotateLeftAction(tr("Rotate Left"), this);
    connect(
      &rotateLeftAction, &QAction::triggered, this, &PinWidget::rotateLeft);
    contextMenu.addAction(&rotateLeftAction);

    QAction increaseOpacityAction(tr("Increase Opacity"), this);
    connect(&increaseOpacityAction,
            &QAction::triggered,
            this,
            &PinWidget::increaseOpacity);
    contextMenu.addAction(&increaseOpacityAction);

    QAction decreaseOpacityAction(tr("Decrease Opacity"), this);
    connect(&decreaseOpacityAction,
            &QAction::triggered,
            this,
            &PinWidget::decreaseOpacity);
    contextMenu.addAction(&decreaseOpacityAction);

    QAction closePinAction(tr("Close"), this);
    connect(&closePinAction, &QAction::triggered, this, &PinWidget::closePin);
    contextMenu.addSeparator();
    contextMenu.addAction(&closePinAction);

    contextMenu.exec(mapToGlobal(pos));
}

void PinWidget::copyToClipboard()
{
    saveToClipboard(m_pixmap);
}
void PinWidget::saveToFile()
{
    hide();
    saveToFilesystemGUI(m_pixmap);
    show();
}
