// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "pinwidget.h"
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

#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QGraphicsDropShadowEffect>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QMoveEvent>
#include <QPainter>
#include <QPinchGesture>
#include <QResizeEvent>
#include <QScreen>
#include <QShowEvent>
#include <QStandardPaths>
#include <QTimer>
#include <QShortcut>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <QWindow>

namespace {
constexpr int MARGIN = 7;
constexpr qreal STEP = 0.03;
constexpr qreal MIN_SIZE = 100.0;

// Chrome is sized relative to the picture, so these are the clamps of that
// ratio rather than fixed pixel sizes. Logical pixels: Qt converts them to the
// density of the monitor the window is on.
constexpr int kMinButtonSize = 18;
constexpr int kMaxButtonSize = 30;
constexpr int kButtonGap = 2;

// Upper bound on the "settle the size after a monitor change" passes. Two are
// normal; a chain longer than this is a feedback loop, not progress.
constexpr int kMaxDpiReasserts = 3;

// Hairline drawn around the capture. A frameless window with a soft drop
// shadow is indistinguishable from the desktop behind it when the screenshot
// is mostly one color, so the pinned image gets a hard black edge.
constexpr int kBorderWidth = 1;

// Small white glyphs, drawn by hand: the pinned image can be any color, so a
// fixed monochrome glyph on a translucent dark chip is the only predictable
// option (QStyle title-bar icons follow the palette and disappear on light
// screenshots). Drawn on a 16px design grid, twice as large, with a device
// pixel ratio of 2: the same icon stays sharp on 100%, 150% and 200% monitors.
QPixmap glyphPixmap(int kind, int size)
{
    const int pixels = qMax(8, size) * 2;
    QPixmap pixmap(pixels, pixels);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(pixels / 16.0, pixels / 16.0);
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
    pixmap.setDevicePixelRatio(2.0);
    return pixmap;
}

// The original pin artwork, tinted green while the window is always-on-top.
QPixmap pinPixmap(bool onTop, int size)
{
    const int pixels = qMax(8, size) * 2;
    QPixmap pixmap = QIcon(PathInfo::whiteIconPath() + QStringLiteral("pin.svg"))
                       .pixmap(QSize(pixels, pixels));
    if (pixmap.isNull()) {
        pixmap = QPixmap(pixels, pixels);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.scale(pixels / 16.0, pixels / 16.0);
        painter.drawEllipse(QRectF(3, 3, 10, 10));
    }
    QPainter painter(&pixmap);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pixmap.rect(),
                     onTop ? QColor(0x35, 0xc7, 0x59) : QColor(Qt::white));
    painter.end();
    pixmap.setDevicePixelRatio(2.0);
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
    // Needed for the resize cursor: without tracking, hovering the padding band
    // produces no mouse move at all.
    setMouseTracking(true);
    setWindowTitle(tr("Pinned image"));
    ConfigHandler conf;
    m_baseColor = conf.uiColor();
    m_hoverColor = conf.contrastUiColor();
    QString closePinnedCaptureShortcut =
      conf.shortcut("TYPE_CLOSE_ACTIVE_PIN_WINDOW");
    m_layout->setContentsMargins(MARGIN, MARGIN, MARGIN, MARGIN);

    m_shadowEffect->setColor(m_baseColor);
    m_shadowEffect->setBlurRadius(2 * MARGIN);
    m_shadowEffect->setOffset(0, 0);
    setGraphicsEffect(m_shadowEffect);
    setWindowOpacity(m_opacity);

    // The document is the original capture at its own resolution; the label is
    // rendered from a ratio-free copy so it can be re-drawn for any monitor
    // density without going through an already-scaled pixmap.
    m_source = m_pixmap.toImage();
    m_source.setDevicePixelRatio(1.0);
    m_contentSize = m_pixmap.deviceIndependentSize().toSize();
    m_intendedContent = m_contentSize;
    m_label->setAlignment(Qt::AlignCenter);
    // The picture is display-only: letting mouse events fall through to the
    // window keeps the edge/corner detection (and its cursor) alive over the
    // picture as well as over the padding band.
    m_label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_layout->addWidget(m_label);

    new QShortcut(
      QKeySequence(closePinnedCaptureShortcut), this, SLOT(close()));
    new QShortcut(Qt::Key_Escape, this, SLOT(close()));

    // `geometry` is the selection in *device* pixels, exactly as the capture
    // overlay produced it (it doubles as the crop rectangle of the physical
    // screenshot). The window lives in logical coordinates, and Qt maps the two
    // per monitor, so the conversion is done against the origin of the monitor
    // the selection sits on - the cursor is still there when this runs.
    QScreen* startScreen = QGuiApplication::screenAt(QCursor::pos());
    if (startScreen == nullptr) {
        startScreen = QGuiApplication::primaryScreen();
    }
    m_dpr = startScreen != nullptr ? startScreen->devicePixelRatio() : 1.0;
    QPoint logicalTopLeft = geometry.topLeft();
    if (startScreen != nullptr && m_dpr > 0.0) {
        const QPoint origin = startScreen->geometry().topLeft();
        logicalTopLeft =
          QPoint(qRound((geometry.left() - origin.x()) / m_dpr) + origin.x(),
                 qRound((geometry.top() - origin.y()) / m_dpr) + origin.y());
    }
    updateLayoutMetrics();
    renderContent();
    adjustSize();
    move(logicalTopLeft - QPoint(m_inset, m_inset));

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
        button->setIconSize(QSize(m_buttonSize, m_buttonSize));
        button->setFixedSize(m_buttonSize, m_buttonSize);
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
    m_pinButton = makeButton(pinPixmap(m_onTop, m_buttonSize), QString());
    m_minButton = makeButton(glyphPixmap(0, m_buttonSize), tr("Minimize"));
    m_maxButton = makeButton(glyphPixmap(1, m_buttonSize), tr("Maximize"));
    m_closeButton = makeButton(glyphPixmap(3, m_buttonSize), tr("Close"));
    // Object names: stable handles for the pin diagnostic and for anyone
    // reading the widget tree (tooltips are translated).
    m_pinButton->setObjectName(QStringLiteral("pinButton"));
    m_minButton->setObjectName(QStringLiteral("minButton"));
    m_maxButton->setObjectName(QStringLiteral("maxButton"));
    m_closeButton->setObjectName(QStringLiteral("closeButton"));
    updatePinButton();
    // The buttons did not exist during the first updateLayoutMetrics() call, so
    // the glyph size was never applied to them.
    m_iconSize = 0;
    updateLayoutMetrics();

    connect(m_pinButton, &QToolButton::clicked, this, &PinWidget::toggleOnTop);
    connect(
      m_minButton, &QToolButton::clicked, this, &QWidget::showMinimized);
    connect(
      m_maxButton, &QToolButton::clicked, this, &PinWidget::toggleMaximize);
    connect(m_closeButton, &QToolButton::clicked, this, &QWidget::close);
}

int PinWidget::uiUnit() const
{
    // One number drives every piece of chrome: button size, padding, shadow.
    // It follows the picture (about 4.4% of the shorter side), so a full-screen
    // pin and a 200px pin look like the same design, just at different sizes.
    // Logical pixels, as everything else in the layout.
    const int shortSide = qMin(m_contentSize.width(), m_contentSize.height());
    return qBound(kMinButtonSize, qRound(shortSide * 0.044), kMaxButtonSize);
}

void PinWidget::updateLayoutMetrics()
{
    m_buttonSize = uiUnit();
    m_inset = qMax(4, qRound(m_buttonSize / 3.0));
    m_layout->setContentsMargins(m_inset, m_inset, m_inset, m_inset);
    // Scale with the chip so the shadow keeps the same softness relative to it.
    if (m_shadowEffect != nullptr) {
        m_shadowEffect->setBlurRadius(2 * m_inset);
    }

    const int iconSize = qMax(10, qRound(m_buttonSize * 0.74));
    for (QToolButton* button :
         { m_pinButton, m_minButton, m_maxButton, m_closeButton }) {
        if (button == nullptr) {
            continue;
        }
        button->setFixedSize(m_buttonSize, m_buttonSize);
    }
    // Re-rendering the glyphs means going through the icon artwork, so it only
    // happens when the size really changed (zooming with the wheel calls this
    // on every step).
    if (iconSize == m_iconSize) {
        return;
    }
    m_iconSize = iconSize;
    for (QToolButton* button :
         { m_pinButton, m_minButton, m_maxButton, m_closeButton }) {
        if (button != nullptr) {
            button->setIconSize(QSize(iconSize, iconSize));
        }
    }
    if (m_pinButton != nullptr) {
        m_pinButton->setIcon(QIcon(pinPixmap(m_onTop, iconSize)));
    }
    if (m_minButton != nullptr) {
        m_minButton->setIcon(QIcon(glyphPixmap(0, iconSize)));
    }
    if (m_maxButton != nullptr) {
        m_maxButton->setIcon(QIcon(glyphPixmap(m_maximized ? 2 : 1, iconSize)));
    }
    if (m_closeButton != nullptr) {
        m_closeButton->setIcon(QIcon(glyphPixmap(3, iconSize)));
    }
}

int PinWidget::resizeHotZone(bool corner) const
{
    // The visual padding (m_inset, 6-10 px) is only as thick as the tool
    // buttons are, which made the border a target the pointer had to hunt for:
    // the resize cursor only appeared after stopping almost exactly on the
    // edge. The grab band therefore stops following the padding and reaches
    // into the picture instead, which is the edge the user actually aims at.
    const int band = qBound(14, m_inset + 10, 22) + (corner ? 6 : 0);
    // A small pin still needs a body left to drag, so the band never covers
    // more than a third of the shorter side.
    const int limit = qMax(6, qMin(width(), height()) / 3);
    return qMin(band, limit);
}

int PinWidget::resizeEdgesAt(const QPoint& pos) const
{
    if (m_maximized) {
        return ResizeNone;
    }
    // The band overlaps the tool buttons on the top edge. That is deliberate
    // and harmless: the buttons are child widgets, so they see the pointer
    // before this window does and keep their own cursor and clicks.
    const int band = resizeHotZone(false);
    const int corner = resizeHotZone(true);
    int edges = ResizeNone;
    if (pos.x() <= band) {
        edges |= ResizeLeft;
    } else if (pos.x() >= width() - 1 - band) {
        edges |= ResizeRight;
    }
    if (pos.y() <= band) {
        edges |= ResizeTop;
    } else if (pos.y() >= height() - 1 - band) {
        edges |= ResizeBottom;
    }
    // Corners get a wider perpendicular half, turning the crossing of the two
    // strips into a square target instead of a thin L, so the diagonal grab is
    // as easy to hit as a straight edge.
    if ((edges & (ResizeTop | ResizeBottom)) != 0) {
        if (pos.x() <= corner) {
            edges |= ResizeLeft;
        } else if (pos.x() >= width() - 1 - corner) {
            edges |= ResizeRight;
        }
    }
    return edges;
}

void PinWidget::applyResizeCursor(int edges)
{
    const bool left = (edges & ResizeLeft) != 0;
    const bool right = (edges & ResizeRight) != 0;
    const bool top = (edges & ResizeTop) != 0;
    const bool bottom = (edges & ResizeBottom) != 0;
    if ((left && top) || (right && bottom)) {
        setCursor(Qt::SizeFDiagCursor); // "\"
    } else if ((right && top) || (left && bottom)) {
        setCursor(Qt::SizeBDiagCursor); // "/"
    } else if (left || right) {
        setCursor(Qt::SizeHorCursor);
    } else if (top || bottom) {
        setCursor(Qt::SizeVerCursor);
    } else {
        unsetCursor();
    }
}

void PinWidget::setShadowEnabled(bool enabled)
{
    if (enabled == (m_shadowEffect != nullptr)) {
        return;
    }
    if (enabled) {
        auto* effect = new QGraphicsDropShadowEffect(this);
        effect->setColor(m_baseColor);
        effect->setBlurRadius(2 * m_inset);
        effect->setOffset(0, 0);
        m_shadowEffect = effect;
        setGraphicsEffect(effect);
        return;
    }
    // QWidget owns its graphics effect and deletes it here, so the pointer must
    // be dropped in the same breath. A drop shadow forces every repaint through
    // an offscreen render of the whole window: fine when idle, far too heavy
    // while the window is being moved or resized at pointer rate.
    setGraphicsEffect(nullptr);
    m_shadowEffect = nullptr;
}

void PinWidget::beginResize(int edges, const QPoint& cursor)
{
    m_resizing = true;
    m_resizeEdges = edges;
    m_resizeStartCursor = cursor;
    m_resizeStartGeometry = geometry();
    m_resizeStartInset = m_inset;
}

void PinWidget::updateResize(const QPoint& cursor)
{
    if (!m_resizing) {
        return;
    }
    const QPoint delta = cursor - m_resizeStartCursor;
    if (delta.manhattanLength() > 0) {
        // Same reasoning as the drag: the offscreen effect render is far too
        // expensive to repeat at pointer rate.
        setShadowEnabled(false);
    }
    const QRect start = m_resizeStartGeometry;
    const int inset = m_resizeStartInset;
    const int startWidth = qMax(1, start.width() - 2 * inset);
    const int startHeight = qMax(1, start.height() - 2 * inset);

    // Free resize: only the dragged edges move, exactly like the border of a
    // normal window. The picture inside keeps its own ratio (renderContent),
    // so changing the width never changes the height of the window.
    qreal width = startWidth;
    qreal height = startHeight;
    if (m_resizeEdges & ResizeLeft) {
        width = startWidth - delta.x();
    } else if (m_resizeEdges & ResizeRight) {
        width = startWidth + delta.x();
    }
    if (m_resizeEdges & ResizeTop) {
        height = startHeight - delta.y();
    } else if (m_resizeEdges & ResizeBottom) {
        height = startHeight + delta.y();
    }

    QScreen* screen = screenForWindow();
    const QRect avail = screen != nullptr
                          ? screen->availableGeometry()
                          : QRect(QPoint(0, 0), QSize(3840, 2160));
    const qreal maxWidth =
      qMax(MIN_SIZE, avail.width() - 2.0 * inset);
    const qreal maxHeight =
      qMax(MIN_SIZE, avail.height() - 2.0 * inset);
    width = qBound(MIN_SIZE, width, maxWidth);
    height = qBound(MIN_SIZE, height, maxHeight);

    const QSize content(qRound(width), qRound(height));
    const QSize windowSize(content.width() + 2 * inset,
                           content.height() + 2 * inset);
    // The dragged edge follows the cursor, the opposite one stays where it was.
    int x = start.left();
    int y = start.top();
    if (m_resizeEdges & ResizeLeft) {
        x = start.right() - windowSize.width() + 1;
    }
    if (m_resizeEdges & ResizeTop) {
        y = start.bottom() - windowSize.height() + 1;
    }
    const QRect target(x, y, windowSize.width(), windowSize.height());
    if (content == m_contentSize && target == geometry()) {
        return;
    }
    m_contentSize = content;
    // The label has to shrink before the window does, otherwise the layout's
    // minimum size (the pixmap) clamps setGeometry() and the pin cannot get
    // smaller.
    renderContent(true);
    m_layout->invalidate();
    m_layout->activate();
    setGeometry(target);
    repositionToolButtons();
}

void PinWidget::finishResize()
{
    if (!m_resizing) {
        return;
    }
    m_resizing = false;
    m_resizeEdges = ResizeNone;
    setShadowEnabled(true);
    // Chrome metrics are recomputed once, at the end: changing the padding on
    // every mouse move would make the window jitter under the cursor.
    updateLayoutMetrics();
    // The padding may have changed size (the buttons scale with the picture),
    // so the box the label really owns is re-read before drawing again.
    const QSize box(width() - 2 * m_inset, height() - 2 * m_inset);
    if (!box.isEmpty()) {
        m_contentSize = box;
        // This is the size the user just chose by hand: the one the pin has to
        // come back to after it is carried to another monitor.
        m_intendedContent = box;
    }
    renderContent();
    // The wheel zoom is measured against the picture that is on screen now, so
    // the next scroll step continues from where the drag left it instead of
    // jumping back to the original size.
    const QSizeF base = m_pixmap.deviceIndependentSize();
    if (base.width() > 0) {
        m_scaleFactor = m_pictureSize.width() / base.width();
    }
    m_currentStepScaleFactor = 1.0;
    repositionToolButtons();
    applyResizeCursor(resizeEdgesAt(mapFromGlobal(QCursor::pos())));
}

void PinWidget::repositionToolButtons()
{
    if (m_pinButton == nullptr) {
        return;
    }
    const int inset = m_inset;
    const int needed = inset * 2 + 4 * m_buttonSize + 3 * kButtonGap;
    // A tiny pinned image cannot host four buttons without covering all of it.
    const bool room = width() >= needed && height() >= m_buttonSize + inset * 2;
    for (QToolButton* button :
         { m_pinButton, m_minButton, m_maxButton, m_closeButton }) {
        button->setVisible(room);
    }
    if (!room) {
        return;
    }
    m_pinButton->move(inset, inset);
    int x = width() - inset - m_buttonSize;
    m_closeButton->move(x, inset);
    x -= m_buttonSize + kButtonGap;
    m_maxButton->move(x, inset);
    x -= m_buttonSize + kButtonGap;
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
    const int iconSize = m_pinButton->iconSize().width();
    m_pinButton->setIcon(QIcon(pinPixmap(m_onTop, iconSize)));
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
        m_restoreContent = m_contentSize;
        m_maximized = true;
        QScreen* screen = screenForWindow();
        const QRect target =
          screen != nullptr ? screen->availableGeometry()
                            : QRect(QPoint(0, 0), QSize(1280, 720));
        setGeometry(target);
        applyMaximizedPixmap();
        updateLayoutMetrics();
        m_maxButton->setIcon(
          QIcon(glyphPixmap(2, m_maxButton->iconSize().width())));
        m_maxButton->setToolTip(tr("Restore"));
    } else {
        m_maximized = false;
        if (!m_restoreContent.isEmpty()) {
            m_contentSize = m_restoreContent;
            m_intendedContent = m_restoreContent;
            renderContent();
        }
        // The layout still carries the maximized minimum size at this point
        // (a QLabel's minimum is its pixmap). Recompute it, otherwise
        // setGeometry() is clamped and the pin stays screen-sized.
        m_layout->invalidate();
        m_layout->activate();
        setGeometry(m_restoreGeometry);
        updateLayoutMetrics();
        m_maxButton->setIcon(
          QIcon(glyphPixmap(1, m_maxButton->iconSize().width())));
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
    const QSize available = size() - QSize(2 * m_inset, 2 * m_inset);
    if (available.width() > 0 && available.height() > 0) {
        m_label->setAlignment(Qt::AlignCenter);
        // Maximized: the box is the whole window, the picture is letterboxed
        // inside it (renderContent fits it, ratio kept).
        m_contentSize = available;
        renderContent();
    }
    m_applyingMaximizedPixmap = false;
}

void PinWidget::renderContent(bool fast)
{
    if (m_source.isNull() || m_label == nullptr || m_contentSize.isEmpty()) {
        return;
    }
    // The picture is fitted INSIDE the box, ratio kept: dragging one edge only
    // changes that axis, and the leftover space becomes a band instead of a
    // stretched screenshot.
    const QSizeF base = m_pixmap.deviceIndependentSize();
    const QSize fitted =
      base.scaled(QSizeF(m_contentSize), Qt::KeepAspectRatio).toSize();
    m_pictureSize = QSize(qMax(1, fitted.width()), qMax(1, fitted.height()));

    // Native pixels for this monitor: the label then claims exactly the fitted
    // size, so the layout does not depend on the density while the picture
    // itself is never resampled twice.
    const QSize deviceSize(
      qMax(1, qRound(m_pictureSize.width() * m_dpr)),
      qMax(1, qRound(m_pictureSize.height() * m_dpr)));
    // A resize drag re-renders on every mouse move: smooth filtering there
    // costs tens of milliseconds on a 4K picture and makes the edge lag behind
    // the cursor. The fast path is swapped for the real one when the drag ends.
    const bool smooth = !fast && ConfigHandler().antialiasingPinZoom();
    QImage scaled = m_source.scaled(deviceSize,
                                    Qt::KeepAspectRatio,
                                    smooth ? Qt::SmoothTransformation
                                           : Qt::FastTransformation);
    QPixmap rendered = QPixmap::fromImage(scaled);
    rendered.setDevicePixelRatio(m_dpr);
    m_label->setPixmap(rendered);
    update();
}

void PinWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (m_maximized) {
        applyMaximizedPixmap();
    } else if (m_dpiGuard) {
        // A monitor change is being absorbed. Qt can follow with the monitor's
        // suggested rect in a later message; that resize is an artefact of the
        // DPI transition, not a size the user asked for, so it is undone
        // instead of adopted.
        if (m_surfaceNudge) {
            // The one-pixel detour that rebuilds the native surface (see
            // reassertContentSize()); not a size to adopt, not a size to undo.
            repositionToolButtons();
            return;
        }
        logSurfaceState("resize(guarded)");
        const QSize target(m_intendedContent.width() + 2 * m_inset,
                           m_intendedContent.height() + 2 * m_inset);
        if (!m_intendedContent.isEmpty() && size() != target &&
            m_dpiReasserts < kMaxDpiReasserts) {
            QTimer::singleShot(0, this, [this]() { reassertContentSize(); });
        }
    } else if (!m_resizing) {
        // The window is authoritative for the box: anything that resizes it
        // from the outside (adjustSize after a zoom, a programmatic resize)
        // must not leave the picture drawn for an older box.
        const QSize box(width() - 2 * m_inset, height() - 2 * m_inset);
        if (!box.isEmpty() && box != m_contentSize) {
            logSurfaceState("resize(adopt)");
            m_contentSize = box;
            renderContent();
        }
    }
    repositionToolButtons();
}

void PinWidget::closePin()
{
    update();
    close();
}
void PinWidget::applyZoom()
{
    // Defensive: the wheel handler already refuses while a gesture is running,
    // but a zoom must never resize the window under the user's drag.
    if (m_source.isNull() || m_maximized || m_dragging || m_resizing) {
        return;
    }
    // The step is relative to the box that is on screen right now, not to the
    // picture's own size. A pin the user has dragged wider (picture letterboxed
    // in a wider box) must keep that shape while zooming, exactly like resizing
    // a window keeps its proportions; deriving the target from the picture's
    // size snapped the window back to the picture's ratio on the first notch.
    const qreal factor = m_currentStepScaleFactor;
    m_currentStepScaleFactor = 1.0;
    if (qFuzzyCompare(factor, 1.0) || m_contentSize.isEmpty()) {
        return;
    }
    QScreen* screen = screenForWindow();
    const QRect avail = screen != nullptr ? screen->availableGeometry()
                                          : QRect(QPoint(0, 0), QSize(3840, 2160));
    const int maxW = qMax(static_cast<int>(MIN_SIZE), avail.width() - 2 * m_inset);
    const int maxH =
      qMax(static_cast<int>(MIN_SIZE), avail.height() - 2 * m_inset);
    const QSize target(
      qBound(static_cast<int>(MIN_SIZE), qRound(m_contentSize.width() * factor),
             maxW),
      qBound(static_cast<int>(MIN_SIZE), qRound(m_contentSize.height() * factor),
             maxH));
    if (target == m_contentSize) {
        return;
    }
    m_contentSize = target;
    m_intendedContent = target;
    renderContent();
    updateLayoutMetrics();
    m_layout->invalidate();
    m_layout->activate();
    // Explicit geometry instead of adjustSize(): adjustSize() derives the window
    // from the pixmap's size hint, which is the picture's own ratio - the very
    // thing this must not impose. The top-left corner stays put.
    setGeometry(QRect(pos(),
                      QSize(target.width() + 2 * m_inset,
                            target.height() + 2 * m_inset)));
    repositionToolButtons();
    // `m_scaleFactor` keeps tracking the picture inside the box, so rotate() can
    // pick a sensible zoom for the new orientation.
    const QSizeF base = m_pixmap.deviceIndependentSize();
    if (!base.isEmpty()) {
        m_scaleFactor = qMin(m_contentSize.width() / base.width(),
                             m_contentSize.height() / base.height());
    }
}

bool PinWidget::scrollEvent(QWheelEvent* event)
{
    // A drag (moving the window) or a border resize owns the geometry while it
    // runs: the wheel must not resize the box out from under the cursor.
    if (m_dragging || m_resizing) {
        return true;
    }
    const auto phase = event->phase();
    bool step = phase == Qt::ScrollPhase::ScrollUpdate;
#if defined(Q_OS_UNIX) || defined(Q_OS_WINDOWS)
    step = step || phase == Qt::ScrollPhase::NoScrollPhase;
#endif
    if (!step) {
        return true;
    }
    const auto angle = event->angleDelta();
    if (angle.y() == 0) {
        return true;
    }
    // One notch is one step relative to what is on screen now: the factor is
    // consumed by applyZoom(), so the next notch starts from the new size.
    // Accumulating it (the old behaviour) made every notch compound and reapply
    // itself on momentum scroll phases.
    m_currentStepScaleFactor = angle.y() > 0 ? 1.0 + STEP : 1.0 - STEP;
    m_expanding = angle.y() > 0;
    applyZoom();
    return true;
}

void PinWidget::enterEvent(QEnterEvent*)
{
    if (m_shadowEffect != nullptr) {
        m_shadowEffect->setColor(m_hoverColor);
    }
}

void PinWidget::leaveEvent(QEvent*)
{
    if (!m_resizing) {
        unsetCursor();
    }
    if (m_shadowEffect != nullptr) {
        m_shadowEffect->setColor(m_baseColor);
    }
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
    // Edges belong to resizing, the picture itself to moving.
    const int edges = resizeEdgesAt(e->position().toPoint());
    if (edges != ResizeNone) {
        raise();
        activateWindow();
        beginResize(edges, e->globalPosition().toPoint());
        e->accept();
        return;
    }
    raise();
    activateWindow();
    beginDrag(e->globalPosition().toPoint());
    e->accept();
}

void PinWidget::mouseMoveEvent(QMouseEvent* e)
{
    if (m_resizing) {
        updateResize(e->globalPosition().toPoint());
        e->accept();
        return;
    }
    if (!m_dragging) {
        // Hover only: show the resize cursor over the padding band.
        applyResizeCursor(resizeEdgesAt(e->position().toPoint()));
        return;
    }
    updateDrag(e->globalPosition().toPoint());
    e->accept();
}

void PinWidget::mouseReleaseEvent(QMouseEvent* e)
{
    if (m_resizing) {
        finishResize();
        e->accept();
        return;
    }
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
    logSurfaceState("drag(begin)");
    m_dragDistance = 0;
    m_ropeDropReady = false;
    m_dragStartCursor = cursor;
    m_dragStartTopLeft = frameGeometry().topLeft();
    m_dragTargetTopLeft = m_dragStartTopLeft;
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
    // Only now the shadow goes away: switching it on the press itself made a
    // plain click blink for a frame.
    setShadowEnabled(false);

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
        // A window that is wider (or taller) than the screen has no valid range
        // to clamp into - std::clamp with lo > hi is undefined behaviour, so the
        // clamp is skipped in that case and the window simply follows the
        // cursor. This happens after zooming a big pin up.
        const int minX = area.left() - width() + keep;
        const int maxX = area.right() - keep;
        if (minX <= maxX) {
            target.setX(std::clamp(target.x(), minX, maxX));
        }
        const int minY = area.top() - height() + keep;
        const int maxY = area.bottom() - keep;
        if (minY <= maxY) {
            target.setY(std::clamp(target.y(), minY, maxY));
        }
    }
    // The window is fully transparent for the whole ghost drag (the small card
    // is what the user sees), so moving it on every mouse move only makes the
    // compositor reposition a translucent top-level window at pointer rate -
    // that is what made other parts of the screen flicker. The target is
    // remembered here and applied once when the drag ends.
    m_dragTargetTopLeft = target;

    // Over the band when the cursor is up there, or when the top edge of the
    // picture itself has been dragged onto the rope - grabbing a tall capture
    // by its middle never brings the cursor close to the top edge.
    const QRect frame(target, size());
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
    setShadowEnabled(true);
    logSurfaceState("drag(pressed off->shadow on)");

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
    if (m_dragTargetTopLeft != m_dragStartTopLeft) {
        // One move, at the end: the window was deliberately left where it was
        // during the drag (see updateDrag), it just has to land where the user
        // let it go.
        move(m_dragTargetTopLeft);
    }
    setWindowOpacity(m_opacity);
    logSurfaceState("drag(end)");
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
    auto rotateTransform = QTransform().rotate(270);
    m_pixmap = m_pixmap.transformed(rotateTransform);
    m_source = m_pixmap.toImage();
    m_source.setDevicePixelRatio(1.0);
    // Keep the zoom the user had: only the base size changed.
    const QSizeF base = m_pixmap.deviceIndependentSize();
    const qreal zoom = m_scaleFactor * m_currentStepScaleFactor;
    m_contentSize =
      QSize(qMax(static_cast<int>(MIN_SIZE), qRound(base.width() * zoom)),
            qMax(static_cast<int>(MIN_SIZE), qRound(base.height() * zoom)));
    if (m_maximized) {
        applyMaximizedPixmap();
    } else {
        renderContent();
        updateLayoutMetrics();
        m_layout->invalidate();
        m_layout->activate();
        adjustSize();
        repositionToolButtons();
    }
}

void PinWidget::rotateRight()
{
    auto rotateTransform = QTransform().rotate(90);
    m_pixmap = m_pixmap.transformed(rotateTransform);
    m_source = m_pixmap.toImage();
    m_source.setDevicePixelRatio(1.0);
    const QSizeF base = m_pixmap.deviceIndependentSize();
    const qreal zoom = m_scaleFactor * m_currentStepScaleFactor;
    m_contentSize =
      QSize(qMax(static_cast<int>(MIN_SIZE), qRound(base.width() * zoom)),
            qMax(static_cast<int>(MIN_SIZE), qRound(base.height() * zoom)));
    if (m_maximized) {
        applyMaximizedPixmap();
    } else {
        renderContent();
        updateLayoutMetrics();
        m_layout->invalidate();
        m_layout->activate();
        adjustSize();
        repositionToolButtons();
    }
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

QScreen* PinWidget::screenForWindow() const
{
    // Ownership follows the window body: the centre decides which monitor the
    // pin belongs to. Using the cursor, the first pixel or the window rectangle
    // makes the scale flip back and forth while a monitor border cuts through
    // the window during a drag.
    if (QScreen* screen = QGuiApplication::screenAt(frameGeometry().center())) {
        return screen;
    }
    if (QWindow* handle = windowHandle()) {
        if (QScreen* screen = handle->screen()) {
            return screen;
        }
    }
    return QGuiApplication::primaryScreen();
}

void PinWidget::trackScreen()
{
    QScreen* screen = screenForWindow();
    if (screen != m_trackedScreen) {
        // Only the monitor that currently owns the window is watched, so a
        // scaling change on some other monitor cannot resize this picture.
        if (m_trackedScreen != nullptr) {
            disconnect(m_trackedScreen.data(), nullptr, this, nullptr);
        }
        m_trackedScreen = screen;
        if (screen != nullptr) {
            connect(screen,
                    &QScreen::logicalDotsPerInchChanged,
                    this,
                    [this]() { applyScreenMetrics(); });
            connect(screen,
                    &QScreen::physicalDotsPerInchChanged,
                    this,
                    [this]() { applyScreenMetrics(); });
        }
    }
    applyScreenMetrics();
}

void PinWidget::applyScreenMetrics()
{
    QScreen* screen = screenForWindow();
    if (screen == nullptr) {
        return;
    }
    const qreal dpr = screen->devicePixelRatio();
    if (qFuzzyCompare(dpr, m_dpr)) {
        return;
    }
    logSurfaceState("dpr(before)");
    // Budget for the settling passes below. A monitor change can legitimately
    // need one or two extra rounds (the platform's suggested rect can arrive a
    // message later), but an unbounded chain of them is a feedback loop that
    // freezes the UI - which is exactly what an earlier attempt at forcing the
    // native size produced. Three is enough for the legitimate cases.
    m_dpiReasserts = 0;
    // The logical size of the window is intentionally kept: the picture should
    // occupy the same share of the desktop regardless of the monitor's scale.
    // What changes is how many real pixels it is drawn with.
    //
    // Keeping it needs re-applying, not just re-rendering. When the window
    // lands on a monitor with another scale, Windows hands over a suggested
    // rectangle expressed in *physical* pixels (a ratio conversion plus the
    // border arithmetic), and Qt applies it. Whatever that rectangle turns out
    // to be, the logical size is then whatever the conversion produced, and
    // resizeEvent() would happily adopt it as the box: the picture comes back
    // smaller, or letterboxed when the two axes rounded differently, until the
    // next manual resize rebuilds the box from scratch. The size the user chose
    // is kept separately in m_intendedContent for exactly this moment.
    m_dpr = dpr;
    if (m_maximized) {
        // A maximized pin has no size of its own: it fills the new monitor.
        const QRect target = screen->availableGeometry();
        if (geometry() != target) {
            setGeometry(target);
        }
        updateLayoutMetrics();
        applyMaximizedPixmap();
        repositionToolButtons();
        logSurfaceState("dpr(after,max)");
        return;
    }
    if (m_resizing) {
        // An edge drag owns the size right now, and its deltas are measured in
        // logical pixels from where the drag started. Re-rendering at the new
        // density is all that is safe mid-gesture; finishResize() re-reads the
        // finished box from the window and records it as the intended size.
        renderContent(true);
        logSurfaceState("dpr(after,resizing)");
        return;
    }
    reassertContentSize();
    logSurfaceState("dpr(after)");
}

void PinWidget::reassertContentSize()
{
    if (m_intendedContent.isEmpty()) {
        return;
    }
    logSurfaceState("reassert(in)");
    ++m_dpiReasserts;
    // Held until this transition has settled: Qt can deliver the monitor's
    // suggested rect in a later message, and that resize must not be adopted as
    // if the user had dragged an edge.
    m_dpiGuard = true;
    m_contentSize = m_intendedContent;
    updateLayoutMetrics();
    m_layout->invalidate();
    m_layout->activate();
    // Render first: the label's pixmap is what the layout measures, so the
    // window has to be sized after the picture is the right size again.
    renderContent();
    const QSize target(m_contentSize.width() + 2 * m_inset,
                       m_contentSize.height() + 2 * m_inset);
    // Rebuild the native surface. Qt keeps a backing store, and on Windows a
    // translucent window keeps a layered DIB, allocated for the density it was
    // created with; a monitor change does not necessarily throw it away. The
    // window is then painted from it at the old scale - a 1.5x render shown on
    // a 100% screen overflows and is clipped to its top-left, a 1.0x render on
    // a 150% screen comes back at two thirds - until something else forces a
    // real resize, which is why starting another drag appeared to fix it.
    // One pixel of size is enough to make Qt allocate a new store, and it is
    // taken back in the same breath, so nothing is ever painted at that size.
    m_surfaceNudge = true;
    if (size() == target) {
        resize(target + QSize(1, 1));
    }
    // Only the size is re-applied; where the window landed (the position
    // Qt/Windows chose for the new monitor) is left alone.
    setGeometry(QRect(pos(), target));
    m_surfaceNudge = false;
    repositionToolButtons();
    QTimer::singleShot(150, this, [this]() { m_dpiGuard = false; });
    logSurfaceState("reassert(out)");
}

void PinWidget::logSurfaceState(const char* where) const
{
    // A monitor-change bug cannot be reasoned about from a single machine with
    // one monitor. Every value that decides what the pin actually paints is
    // dumped instead, so a mis-scaled picture can be traced to the one that
    // disagrees with the rest. Only transition points write here - a monitor
    // change, a resize that is being adopted, the ends of a drag - so the file
    // stays small; it is capped anyway.
    const QString dir = QStandardPaths::writableLocation(
                          QStandardPaths::AppLocalDataLocation) +
                        QStringLiteral("/logs");
    QDir().mkpath(dir);
    QFile file(dir + QStringLiteral("/pin-dpi.log"));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        return;
    }
    // A forgotten run must not grow this without bound.
    if (file.size() > 200 * 1024) {
        file.close();
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return;
        }
    }
    const QWindow* handle = windowHandle();
    QScreen* owner = screenForWindow();
    const QPixmap pixmap =
      m_label != nullptr ? m_label->pixmap(Qt::ReturnByValue) : QPixmap();
    const QSize labelSize = m_label != nullptr ? m_label->size() : QSize();
    const QRect geo = geometry();
    QString line;
    line += QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz"));
    line += QLatin1Char(' ') + QLatin1String(where);
    line += QStringLiteral(" | dpr win=%1 scr=%2 my=%3")
              .arg(handle != nullptr ? double(handle->devicePixelRatio()) : -1.0,
                   0,
                   'g',
                   3)
              .arg(owner != nullptr ? double(owner->devicePixelRatio()) : -1.0,
                   0,
                   'g',
                   3)
              .arg(m_dpr, 0, 'g', 3);
    line += QStringLiteral(" scr=%1")
              .arg(owner != nullptr ? owner->name() : QStringLiteral("?"));
#ifdef Q_OS_WIN
    if (const HWND native = reinterpret_cast<HWND>(const_cast<PinWidget*>(this)->winId());
        native != nullptr) {
        RECT rect{};
        if (GetWindowRect(native, &rect)) {
            line += QStringLiteral(" | native %1x%2 px")
                      .arg(rect.right - rect.left)
                      .arg(rect.bottom - rect.top);
        }
    }
#endif
    line += QStringLiteral(" | geo %1,%2 %3x%4")
              .arg(geo.x())
              .arg(geo.y())
              .arg(geo.width())
              .arg(geo.height());
    line += QStringLiteral(" | content %1x%2 intended %3x%4 pic %5x%6")
              .arg(m_contentSize.width())
              .arg(m_contentSize.height())
              .arg(m_intendedContent.width())
              .arg(m_intendedContent.height())
              .arg(m_pictureSize.width())
              .arg(m_pictureSize.height());
    line += QStringLiteral(" | label %1x%2 pix %3x%4 pixDpr=%5 dip %6x%7")
              .arg(labelSize.width())
              .arg(labelSize.height())
              .arg(pixmap.width())
              .arg(pixmap.height())
              .arg(pixmap.devicePixelRatio(), 0, 'g', 3)
              .arg(qRound(pixmap.deviceIndependentSize().width()))
              .arg(qRound(pixmap.deviceIndependentSize().height()));
    line += QStringLiteral(" | max=%1 drag=%2 resize=%3 guard=%4 shadow=%5")
              .arg(m_maximized ? 1 : 0)
              .arg(m_dragging ? 1 : 0)
              .arg(m_resizing ? 1 : 0)
              .arg(m_dpiGuard ? 1 : 0)
              .arg(m_shadowEffect != nullptr ? 1 : 0);
    line += QLatin1Char('\n');
    file.write(line.toUtf8());
    file.close();
}

void PinWidget::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (m_screenSignalConnected == false) {
        if (QWindow* handle = windowHandle()) {
            connect(handle,
                    &QWindow::screenChanged,
                    this,
                    [this](QScreen*) { trackScreen(); });
            m_screenSignalConnected = true;
        }
    }
    trackScreen();
}

void PinWidget::moveEvent(QMoveEvent* event)
{
    QWidget::moveEvent(event);
    // Cheap (a point lookup and a pointer compare) and only acts when the body
    // of the window really entered another monitor.
    trackScreen();
}

bool PinWidget::event(QEvent* event)
{
    switch (event->type()) {
        case QEvent::ScreenChangeInternal:
        case QEvent::DevicePixelRatioChange:
            trackScreen();
            break;
        case QEvent::Gesture:
            return gestureEvent(static_cast<QGestureEvent*>(event));
        case QEvent::Wheel:
            // Dragging always wins over zooming. A wheel/touchpad scroll that
            // arrives mid-drag used to resize the picture and snap the window
            // onto it, which both fought the drag and cancelled the letterbox
            // the user had just made by resizing the window.
            if (m_maximized || m_dragging || m_resizing) {
                return true;
            }
            return scrollEvent(static_cast<QWheelEvent*>(event));
        default:
            break;
    }
    return QWidget::event(event);
}

void PinWidget::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event)
    if (m_label == nullptr || m_label->size().isEmpty()) {
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);

    const QRect box = m_label->geometry();
    const QSize picture =
      m_pictureSize.isEmpty() ? box.size() : m_pictureSize;
    const QRect pictureRect(
      box.topLeft() + QPoint((box.width() - picture.width()) / 2,
                             (box.height() - picture.height()) / 2),
      picture);

    // Letterbox band. The window resizes on each axis independently, so a
    // picture that does not fill it leaves empty space on one axis; it has to be
    // painted, because the window itself is translucent and the desktop would
    // otherwise show through the gap.
    if (pictureRect.size() != box.size()) {
        painter.fillRect(box, QColor(Qt::white));
    }

    // Hard black hairline hugging the capture, drawn in the margin just
    // outside the label (the label is a child widget and paints over anything
    // inside its own rect). The frameless window plus a soft drop shadow is
    // not enough to read as an edge: a screenshot of a white page pinned on a
    // white background looks like part of the desktop.
    painter.setPen(QPen(Qt::black, kBorderWidth));
    // Four explicit lines instead of drawRect(): drawRect() grows the
    // outline by a pixel, which put the right/bottom edge one pixel
    // further out than the left/top one.
    const int left = pictureRect.left() - kBorderWidth;
    const int right = pictureRect.right() + kBorderWidth;
    const int top = pictureRect.top() - kBorderWidth;
    const int bottom = pictureRect.bottom() + kBorderWidth;
    painter.drawLine(left, top, right, top);
    painter.drawLine(left, bottom, right, bottom);
    painter.drawLine(left, top, left, bottom);
    painter.drawLine(right, top, right, bottom);
}

void PinWidget::pinchTriggered(QPinchGesture* gesture)
{
    const QPinchGesture::ChangeFlags changeFlags = gesture->changeFlags();
    if (changeFlags & QPinchGesture::ScaleFactorChanged) {
        // applyZoom() consumes the step, so it has to be a ratio against the
        // previous event, not the gesture's running total.
        const qreal total = gesture->totalScaleFactor();
        const qreal previous = m_pinchTotalFactor > 0 ? m_pinchTotalFactor : 1.0;
        m_pinchTotalFactor = total;
        m_currentStepScaleFactor = previous > 0 ? total / previous : 1.0;
        m_expanding = m_currentStepScaleFactor > 1.0;
        applyZoom();
    }
    if (gesture->state() == Qt::GestureFinished) {
        m_pinchTotalFactor = 1.0;
        m_currentStepScaleFactor = 1.0;
        m_expanding = false;
    }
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
