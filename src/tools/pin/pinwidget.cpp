// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "pinwidget.h"
#include "utils/uitheme.h"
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
#include <QPointer>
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
#include <QElapsedTimer>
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

// ---------------------------------------------------------------------------
// Diagnostic trace
//
// Off unless AISHOT_PIN_TRACE is set, and strictly read-only: it samples the
// state and formats it. It never touches geometry, never calls processEvents,
// never repaints, so switching it on cannot change the behaviour it observes.
// ---------------------------------------------------------------------------
bool pinTraceEnabled()
{
    static const bool enabled = qEnvironmentVariableIsSet("AISHOT_PIN_TRACE");
    return enabled;
}

qint64 pinTraceClock()
{
    static QElapsedTimer timer = [] {
        QElapsedTimer started;
        started.start();
        return started;
    }();
    return timer.elapsed();
}

// A GUI-subsystem process has no console for qInfo(), so the trace goes to a
// file: %TEMP%\aishot-pin-trace.txt, truncated when the process starts.
QFile* pinTraceFile()
{
    static QFile* file = [] {
        auto* opened =
          new QFile(QDir::tempPath() + QStringLiteral("/aishot-pin-trace.txt"));
        opened->open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text);
        return opened;
    }();
    return file;
}

#ifdef Q_OS_WIN
// The density Windows itself reports for the window. Qt's own idea can differ
// (and can lag by an event), and telling the two apart is the point of the
// trace: a scaled-by-2 picture under an unchanged window geometry means the
// drawing path believes a density the window no longer has.
UINT windowDpiFor(WId id)
{
    static auto getDpiForWindow = []() -> UINT(WINAPI*)(HWND) {
        const HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
        if (user32 == nullptr) {
            return nullptr;
        }
        return reinterpret_cast<UINT(WINAPI*)(HWND)>(
          reinterpret_cast<void*>(::GetProcAddress(user32, "GetDpiForWindow")));
    }();
    if (getDpiForWindow == nullptr || id == 0) {
        return 0;
    }
    return getDpiForWindow(reinterpret_cast<HWND>(id));
}
#endif

// Compact formatting for the trace: x,y WxH for rectangles, WxH otherwise.
QString geoText(const QRect& rect)
{
    return QStringLiteral("%1,%2 %3x%4")
      .arg(rect.x())
      .arg(rect.y())
      .arg(rect.width())
      .arg(rect.height());
}

QString geoText(const QSize& size)
{
    return QStringLiteral("%1x%2").arg(size.width()).arg(size.height());
}

QString geoText(const QSizeF& size)
{
    return QStringLiteral("%1x%2")
      .arg(size.width(), 0, 'f', 1)
      .arg(size.height(), 0, 'f', 1);
}

QString geoText(const QPoint& point)
{
    return QStringLiteral("%1,%2").arg(point.x()).arg(point.y());
}
} // namespace

// Every trace call site goes through this: with the variable unset the
// string is never built, so an ordinary run pays nothing for a diagnostic
// that samples several rectangles per mouse move.
#define PINTRACE(where)                                                        \
    do {                                                                      \
        if (pinTraceEnabled()) {                                              \
            trace(where);                                                     \
        }                                                                     \
    } while (false)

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
    connect(&UiTheme::instance(), &UiTheme::changed, this, [this] {
        m_baseColor = UiTheme::instance().main;
        m_hoverColor = UiTheme::instance().contrast;
        if (m_shadowEffect) {
            m_shadowEffect->setColor(m_controlsVisible ? m_hoverColor : m_baseColor);
        }
        update();
    });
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
    m_sizeWriter = "ctor/adjustSize";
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
    PINTRACE(QStringLiteral("ctor done startScreenDpr=%1").arg(m_dpr, 0, 'f', 2));
}

#ifdef Q_OS_WIN
bool PinWidget::nativeEvent(const QByteArray& eventType,
                            void* message,
                            qintptr* result)
{
    Q_UNUSED(eventType)
    auto* msg = static_cast<MSG*>(message);
    const QSize intended = intendedWindowSize();
    if (!intended.isEmpty() && !m_maximized) {
        switch (msg->message) {
            case WM_GETDPISCALEDSIZE: {
                // wParam = the target monitor's DPI, lParam = SIZE* to fill in
                // physical pixels. Answering with the user's own box (converted
                // for the new density) makes Windows *suggest* exactly the
                // rectangle this window wants, so Qt applies a geometry it
                // computed itself - backing store, ratio and geometry stay in
                // step, and no correction is needed afterwards.
                const UINT dpi = static_cast<UINT>(msg->wParam);
                auto* size = reinterpret_cast<SIZE*>(msg->lParam);
                if (dpi > 0 && size != nullptr) {
                    size->cx = qRound(intended.width() * dpi / 96.0);
                    size->cy = qRound(intended.height() * dpi / 96.0);
                    PINTRACE(QStringLiteral(
                               "nativeEvent GETDPISCALEDSIZE dpi=%1 -> %2x%3")
                               .arg(dpi)
                               .arg(size->cx)
                               .arg(size->cy));
                    *result = TRUE;
                    return true;
                }
                break;
            }
            case WM_DPICHANGED: {
                // Belt and braces: some transitions arrive with a suggested
                // rectangle that still carries the old physical size. Keep the
                // position Windows chose, replace the size with the user's.
                const UINT dpi = LOWORD(msg->wParam);
                auto* rect = reinterpret_cast<RECT*>(msg->lParam);
                if (dpi > 0 && rect != nullptr) {
                    const int cx = qRound(intended.width() * dpi / 96.0);
                    const int cy = qRound(intended.height() * dpi / 96.0);
                    if (rect->right - rect->left != cx ||
                        rect->bottom - rect->top != cy) {
                        PINTRACE(QStringLiteral(
                                   "nativeEvent DPICHANGED dpi=%1 suggested="
                                   "%2x%3 -> %4x%5")
                                   .arg(dpi)
                                   .arg(rect->right - rect->left)
                                   .arg(rect->bottom - rect->top)
                                   .arg(cx)
                                   .arg(cy));
                        rect->right = rect->left + cx;
                        rect->bottom = rect->top + cy;
                    }
                }
                break;
            }
            default:
                break;
        }
    }
    return QWidget::nativeEvent(eventType, message, result);
}
#endif

void PinWidget::createToolButtons()
{
    auto makeButton = [this](const QPixmap& pixmap, const QString& tip) {
        auto* button = new QToolButton(this);
        button->setIcon(QIcon(pixmap));
        button->setIconSize(QSize(m_buttonSize, m_buttonSize));
        button->setFixedSize(m_buttonSize, m_buttonSize);
        button->setToolTip(tip);
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::NoFocus);
        button->setAutoRaise(true);
        button->raise();
        return button;
    };

    // Pin toggle in the top-left corner, window buttons top-right (title-bar
    // convention). Keep them off the image while the pointer is elsewhere.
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
            button->setStyleSheet(QStringLiteral(
              "QToolButton{border:1px solid rgba(255,255,255,94);border-radius:%1px;"
              "background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 rgba(54,54,60,206),"
              "stop:1 rgba(20,20,24,202));}"
              "QToolButton:hover{background:rgba(55,55,62,245);}"
              "QToolButton#closeButton:hover{background:#D73443;}"
              "QToolButton:pressed{background:#151518;}").arg(m_buttonSize / 2));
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
    PINTRACE(QStringLiteral("setShadowEnabled(%1) currentEffect=%2")
            .arg(enabled ? 1 : 0)
            .arg(m_shadowEffect != nullptr ? 1 : 0));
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

void PinWidget::beginResize(int edges, const QPointF& cursor)
{
    m_resizing = true;
    m_resizeEdges = edges;
    m_resizeStartCursor = cursor;
    m_resizeStartGeometry = geometry();
    m_resizeStartInset = m_inset;
}

void PinWidget::updateResize(const QPointF& cursor)
{
    if (!m_resizing) {
        return;
    }
    const QPointF delta = cursor - m_resizeStartCursor;
    if (!delta.isNull()) {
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

    // The limit spans every screen, not the one the window happens to belong to
    // right now: a pin straddling the border must be able to grow past either
    // monitor's width without being clamped the moment the attribution flips.
    QRect avail = screenUnion();
    if (avail.isNull()) {
        avail = QRect(QPoint(0, 0), QSize(3840, 2160));
    }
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
    m_sizeWriter = "updateResize";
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
    PINTRACE(QStringLiteral("finishResize begin"));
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
    // Same as a drag: the density is adopted once the gesture is over.
    trackScreen();
    PINTRACE(QStringLiteral("finishResize done"));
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
        button->setVisible(room && m_controlsVisible);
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
        // Chrome metrics have to follow the restored box BEFORE the layout is
        // laid out and before the window is sized: the padding is derived from
        // the content (a maximized pin carries a wider one), and the layout's
        // minimum size - a QLabel's minimum is its pixmap - plus that padding is
        // what setGeometry() gets clamped to. Doing this in the other order left
        // the minimum computed with the maximized padding, so restoring grew the
        // window by 8 logical pixels (660x440 instead of 652x432).
        updateLayoutMetrics();
        m_layout->invalidate();
        m_layout->activate();
        setGeometry(m_restoreGeometry);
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
    PINTRACE(QStringLiteral("renderContent fast=%1 src=%2 device=%3")
            .arg(fast ? 1 : 0)
            .arg(geoText(m_source.size()), geoText(deviceSize)));
}

void PinWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    // `writer` is who asked for this resize. Anything the platform did on its
    // own (WM_DPICHANGED's suggested rectangle, a monitor change) arrives with
    // "platform" here, which is the first thing worth knowing when the size goes
    // wrong after the button is released.
    const QString incoming =
      QStringLiteral("resizeEvent %1 -> %2 by=%3")
        .arg(geoText(event->oldSize()), geoText(event->size()))
        .arg(QString::fromLatin1(m_sizeWriter));
    m_sizeWriter = "platform";
    if (m_maximized) {
        applyMaximizedPixmap();
        repositionToolButtons();
        PINTRACE(incoming + QStringLiteral(" [maximized]"));
        return;
    }
    if (m_resizing) {
        // The edge drag owns the size; updateResize() set it deliberately.
        repositionToolButtons();
        PINTRACE(incoming + QStringLiteral(" [resizing]"));
        return;
    }
    if (m_fixingSize) {
        PINTRACE(incoming + QStringLiteral(" [own correction]"));
        return; // our own correction arriving back
    }
    // The user's logical size is the only authority, and it is asserted here for
    // every resize the platform performs - including the ones that land in the
    // middle of a drag. Windows hands over a suggested rectangle when the window
    // reaches a monitor with another scaling, in physical pixels: for 200% ->
    // 100% that rectangle is the old *physical* size, so accepting it doubles the
    // window's logical size, and the picture (still drawn for the old box) ends
    // up shrunk inside a bigger frame. Refusing it while the pointer is down is
    // not an option either: the release path is exactly where the correction used
    // to be skipped, which is how the wrong size survived the gesture.
    //
    // The comparison uses the size the event announces, not geometry(): Qt
    // delivers a resize event while geometry() can still hold the previous size,
    // and comparing against that stale value let the suggested rectangle through.
    const QSize target = intendedWindowSize();
    if (!target.isEmpty()) {
        if (event->size() != target || geometry().size() != target) {
            PINTRACE(incoming + QStringLiteral(" [platform size != intended %1]")
                               .arg(geoText(target)));
            // NOT setGeometry() from here. This handler runs inside the
            // platform's DPI change, and a re-entrant resize makes Qt apply the
            // new geometry with the old density: the backing store stayed at
            // 918x618 pixels while claiming a ratio of 2, so the picture was
            // composited into the top-left quadrant of the window (measured on
            // the 100% -> 200% crossing). The correction runs once, after the
            // platform has finished, and by then the answer to
            // WM_GETDPISCALEDSIZE usually made the size right in the first place.
            if (!m_sizeFixQueued) {
                m_sizeFixQueued = true;
                QMetaObject::invokeMethod(
                  this,
                  [this]() {
                      m_sizeFixQueued = false;
                      applyIntendedSize();
                  },
                  Qt::QueuedConnection);
            }
            return;
        }
        m_sizeCorrections = 0;
    }
    // The window is authoritative for the box when it changed for a legitimate
    // reason (first show, zoom, maximize restore): never leave the picture
    // drawn for an older box.
    const QSize box = event->size() - QSize(2 * m_inset, 2 * m_inset);
    if (!box.isEmpty() && box != m_contentSize) {
        m_contentSize = box;
        renderContent();
    }
    repositionToolButtons();
    PINTRACE(incoming + QStringLiteral(" [accepted box=%1]").arg(geoText(box)));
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
    m_sizeWriter = "applyZoom";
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
    m_controlsVisible = true;
    repositionToolButtons();
    if (m_shadowEffect != nullptr) {
        m_shadowEffect->setColor(m_hoverColor);
    }
}

void PinWidget::leaveEvent(QEvent*)
{
    m_controlsVisible = false;
    repositionToolButtons();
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
        beginResize(edges, e->globalPosition());
        e->accept();
        return;
    }
    raise();
    activateWindow();
    beginDrag(e->globalPosition());
    e->accept();
}

void PinWidget::mouseMoveEvent(QMouseEvent* e)
{
    if (m_resizing) {
        updateResize(e->globalPosition());
        e->accept();
        return;
    }
    if (!m_dragging) {
        // Hover only: show the resize cursor over the padding band.
        applyResizeCursor(resizeEdgesAt(e->position().toPoint()));
        return;
    }
    updateDrag(e->globalPosition());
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
    finishDrag(e->globalPosition());
    e->accept();
}

bool PinWidget::ropeDropAvailable() const
{
    return !m_fromRope && RopeWindow::instance()->isEnabled();
}

void PinWidget::beginDrag(const QPointF& cursor)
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
    m_dragStartTopLeft = QPointF(frameGeometry().topLeft());
    m_dragTargetTopLeft = m_dragStartTopLeft;
    m_dragGrab = cursor - m_dragStartTopLeft;
}

void PinWidget::updateDrag(const QPointF& cursor)
{
    const QPointF delta = cursor - m_dragStartCursor;
    m_dragDistance = std::max(
      m_dragDistance, qRound(std::abs(delta.x()) + std::abs(delta.y())));
    if (m_dragDistance < 4) {
        return; // a click, not a drag
    }
    // Only now the shadow goes away: switching it on the press itself made a
    // plain click blink for a frame.
    setShadowEnabled(false);

    if (!ropeDropAvailable()) {
        move((m_dragStartTopLeft + delta).toPoint());
        return;
    }

    RopeDragGhost* ghost = RopeDragGhost::instance();
    if (!ghost->isActive()) {
        ghost->begin(m_pixmap, frameGeometry(), m_dragGrab.toPoint());
        // Fade out instead of hide(): a hidden window loses the implicit mouse
        // grab and the drag would stop right there.
        setWindowOpacity(0.0);
    }
    QPointF target = m_dragStartTopLeft + delta;
    // The clamp uses the union of every screen, not the monitor under the
    // cursor. Clamping to the cursor's monitor re-targeted the window the
    // instant the pointer crossed the border, which is the sideways jump the
    // user could see while dragging from one monitor to the other.
    const QRect area = screenUnion();
    if (!area.isNull()) {
        constexpr int keep = 120;
        // A window wider (or taller) than the desktop has no valid range to
        // clamp into - std::clamp with lo > hi is undefined behaviour - so the
        // clamp is skipped there and the window simply follows the cursor.
        const int minX = area.left() - width() + keep;
        const int maxX = area.right() - keep;
        if (minX <= maxX) {
            target.setX(qBound(qreal(minX), target.x(), qreal(maxX)));
        }
        const int minY = area.top() - height() + keep;
        const int maxY = area.bottom() - keep;
        if (minY <= maxY) {
            target.setY(qBound(qreal(minY), target.y(), qreal(maxY)));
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
    const QRect frame(target.toPoint(), size());
    const QPoint topEdge(frame.center().x(), frame.top());
    const QPoint cursorPoint = cursor.toPoint();
    const bool nearTop = RopeWindow::instance()->acceptsDrop(cursorPoint) ||
                         RopeWindow::instance()->acceptsDrop(topEdge);
    if (nearTop && !m_ropeDropReady) {
        // Only on entry: reveal() re-lays out the row and restarts the spring,
        // which is not something to do on every mouse move.
        RopeWindow::instance()->reveal(true, false, 2000);
    }
    m_ropeDropReady = nearTop;
    ghost->updateTo(cursorPoint);
}

void PinWidget::finishDrag(const QPointF& cursor)
{
    Q_UNUSED(cursor)
    m_dragging = false;
    m_ropeDropReady = false;
    setShadowEnabled(true);
    PINTRACE(QStringLiteral("finishDrag begin"));

    RopeDragGhost* ghost = RopeDragGhost::instance();
    if (!ghost->isActive()) {
        // Plain move (the window followed the pointer on every mouse move). The
        // gesture is over, so this is where the density is adopted and the
        // user's logical size is re-asserted. Returning without it left the
        // 1x/2x picture and the platform's suggested rectangle in place for
        // good, which is the state the next drag then had to repair.
        PINTRACE(QStringLiteral("finishDrag -> plain move, adopting monitor"));
        trackScreen();
        PINTRACE(QStringLiteral("finishDrag plain move done"));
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
        return;
    }

    // Aborted: put the picture back and let the window be usable again.
    ghost->end();
    if (m_dragTargetTopLeft != m_dragStartTopLeft) {
        // One move, at the end: the window was deliberately left where it was
        // during the drag (see updateDrag), it just has to land where the user
        // let it go.
        move(m_dragTargetTopLeft.toPoint());
    }
    // Adopt the density *before* the window becomes visible again: the platform
    // hands over the new monitor with a paint buffer that still has the old pixel
    // count, and doing this after setWindowOpacity() put that half-scale frame on
    // screen for a frame at every release.
    trackScreen();
    setWindowOpacity(m_opacity);
    PINTRACE(QStringLiteral("finishDrag done"));
}

void PinWidget::hangOnRopeAt(const QRect& from)
{
    const auto generation = RopeDragGhost::instance()->holdForSave();
    const auto image = m_pixmap.toImage();
    QPointer<PinWidget> pin(this);
    RopeStore::instance().addImageAsync(
      image, [pin, from, generation, image](const QString& id) {
          auto* ghost = RopeDragGhost::instance();
          if (pin) {
              auto* rope = RopeWindow::instance();
              if (id.isEmpty() || !rope->isEnabled()) {
                  pin->setWindowOpacity(pin->m_opacity);
              } else {
                  rope->landNewShot(id, from, image, pin);
                  QTimer::singleShot(700, pin, [pin] { pin->close(); });
              }
          }
          ghost->finishSave(generation);
      });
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
    // The rotated picture is the size the user now has: it has to become the
    // intended box as well, otherwise the assertion in resizeEvent would put the
    // pre-rotation size back.
    m_intendedContent = m_contentSize;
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
    // The rotated picture is the size the user now has: it has to become the
    // intended box as well, otherwise the assertion in resizeEvent would put the
    // pre-rotation size back.
    m_intendedContent = m_contentSize;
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

void PinWidget::trace(const QString& where) const
{
    if (!pinTraceEnabled()) {
        return;
    }
    QWindow* handle = windowHandle();
    QScreen* screen = handle != nullptr ? handle->screen() : nullptr;
    const QPixmap picture =
      m_label != nullptr ? m_label->pixmap(Qt::ReturnByValue) : QPixmap();
    const QSizeF pictureLogical =
      picture.isNull() ? QSizeF() : picture.deviceIndependentSize();

    QString line = QStringLiteral("PINTRACE %1 | %2")
                     .arg(pinTraceClock(), 6)
                     .arg(where);
    line += QStringLiteral(" | hwnd=%1 hmon=scr%2 scrDpr=%3 qtDpr=%4")
              .arg(winId() != 0 ? QString::number(quintptr(winId()), 16)
                                 : QStringLiteral("none"))
              .arg(screen != nullptr ? QGuiApplication::screens().indexOf(screen)
                                     : -1)
              .arg(screen != nullptr ? screen->devicePixelRatio() : 0.0, 0, 'f',
                   2)
              .arg(devicePixelRatioF(), 0, 'f', 2);
#ifdef Q_OS_WIN
    line += QStringLiteral(" winDpi=%1").arg(windowDpiFor(winId()));
#endif
    line += QStringLiteral(" | geom=%1 frame=%2 contents=%3")
              .arg(geoText(geometry()), geoText(frameGeometry()),
                   geoText(contentsRect()));
    line += QStringLiteral(
              " | box=%1 intended=%2 picture=%3 inset=%4 btn=%5 m_dpr=%6")
              .arg(geoText(m_contentSize), geoText(m_intendedContent),
                   geoText(m_pictureSize))
              .arg(m_inset)
              .arg(m_buttonSize)
              .arg(m_dpr, 0, 'f', 2);
    line += QStringLiteral(" | lbl=%1 pm=%2 pmDpr=%3 pmLogical=%4 hint=%5 "
                           "minHint=%6")
              .arg(m_label != nullptr ? geoText(m_label->geometry())
                                      : QStringLiteral("none"),
                   geoText(picture.size()))
              .arg(picture.isNull() ? 0.0 : picture.devicePixelRatio(), 0, 'f',
                   2)
              .arg(geoText(pictureLogical))
              .arg(m_label != nullptr ? geoText(m_label->sizeHint())
                                      : QStringLiteral("none"),
                   m_label != nullptr ? geoText(m_label->minimumSizeHint())
                                      : QStringLiteral("none"));
    line += QStringLiteral(" | st drag=%1 rs=%2 max=%3 fix=%4 shadow=%5 "
                           "writer=%6")
              .arg(m_dragging ? 1 : 0)
              .arg(m_resizing ? 1 : 0)
              .arg(m_maximized ? 1 : 0)
              .arg(m_fixingSize ? 1 : 0)
              .arg(m_shadowEffect != nullptr ? 1 : 0)
              .arg(QString::fromLatin1(m_sizeWriter));
    if (QFile* file = pinTraceFile(); file != nullptr && file->isOpen()) {
        file->write(line.toUtf8());
        file->write("\n");
        file->flush();
    }
}

QScreen* PinWidget::screenForWindow() const
{
    // Ownership is the native window's own screen. Qt keeps it in sync with the
    // platform rule Windows uses (the monitor the window belongs to), and it
    // does not depend on the window's size - unlike a point such as the centre,
    // which moves whenever the window is resized and therefore bounced this pin
    // between two densities while it straddled a border.
    if (QWindow* handle = windowHandle()) {
        if (QScreen* screen = handle->screen()) {
            return screen;
        }
    }
    if (QScreen* screen = QGuiApplication::screenAt(frameGeometry().center())) {
        return screen;
    }
    return QGuiApplication::primaryScreen();
}

QRect PinWidget::screenUnion() const
{
    QRect united;
    for (const QScreen* screen : QGuiApplication::screens()) {
        const QRect area = screen->availableGeometry();
        united = united.isNull() ? area : united.united(area);
    }
    return united;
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
    // A gesture owns the geometry for as long as it lasts. Re-scaling in the
    // middle of a drag is exactly what made a pin crossing the border jump,
    // lose the pointer and finally freeze: the density changed, the size was
    // re-applied, the window moved under the cursor, the attribution changed
    // back, and the pair repeated forever. The density is applied once, when
    // the gesture ends (finishDrag()/finishResize() call trackScreen() again).
    if (m_dragging || m_resizing) {
        PINTRACE(QStringLiteral("applyScreenMetrics -> deferred (gesture)"));
        return;
    }
    QScreen* screen = screenForWindow();
    if (screen == nullptr) {
        return;
    }
    const qreal dpr = screen->devicePixelRatio();
    PINTRACE(QStringLiteral("applyScreenMetrics screenDpr=%1 widgetDpr=%2")
            .arg(dpr, 0, 'f', 2)
            .arg(devicePixelRatioF(), 0, 'f', 2));
    if (qFuzzyCompare(dpr, m_dpr)) {
        return;
    }
    // Only the density changes. The logical size the user chose is kept: that
    // is the whole contract for crossing monitors, and it is why nothing here
    // multiplies or divides the geometry by the ratio.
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
        return;
    }
    // Re-rasterise the original pixels for the new density, in the same logical
    // box, then make the window match that box again.
    m_contentSize = m_intendedContent;
    renderContent();
    applyIntendedSize();
    // Qt rebuilds the paint buffer when the *logical* size changes. A pure
    // density change keeps the logical size, so the buffer keeps the previous
    // pixel count while claiming the new ratio - the picture is then composited
    // into the top-left quarter of the window. Measured after a 100% -> 200%
    // crossing in the ghost (rope-card) drag path: surface 918x618 pixels at
    // ratio 2.0 for a window that is 1836x1236 pixels, which is exactly the
    // "picture shrank / only a corner is visible" the user reports, and why
    // starting another drag seemed to repair it (that path repaints).
    //
    // One point and back, in the same event-loop turn: the size change is what
    // makes Qt resize the buffer, and because it happens before any paint there
    // is nothing to see. Guarded by m_fixingSize so the two resize events do not
    // trip the intended-size assertion.
    const QSize nudgeTarget = intendedWindowSize();
    if (!nudgeTarget.isEmpty()) {
        m_fixingSize = true;
        setGeometry(QRect(pos(), nudgeTarget + QSize(1, 1)));
        setGeometry(QRect(pos(), nudgeTarget));
        m_fixingSize = false;
    }
    repositionToolButtons();
    PINTRACE(QStringLiteral("applyScreenMetrics adopted dpr=%1").arg(m_dpr, 0, 'f', 2));
}

QSize PinWidget::intendedWindowSize() const
{
    if (m_intendedContent.isEmpty()) {
        return QSize();
    }
    return QSize(m_intendedContent.width() + 2 * m_inset,
                 m_intendedContent.height() + 2 * m_inset);
}

void PinWidget::applyIntendedSize(const QSize& observed)
{
    // An edge drag owns the size (updateResize writes it). A plain move does
    // not: the pointer is moving the window, never its size, so the user's box
    // stays authoritative even while the button is down.
    if (m_maximized || m_resizing) {
        return;
    }
    const QSize target = intendedWindowSize();
    if (target.isEmpty()) {
        return;
    }
    const QSize announced = observed.isValid() ? observed : size();
    if (announced == target && geometry().size() == target) {
        return;
    }
    // A platform that insists on its own rectangle would otherwise turn this
    // into a ping-pong. The budget is scoped to a burst of corrections: a real
    // monitor crossing needs a handful of them within a few milliseconds, while
    // a fight with the window manager produces them back to back forever. Once
    // 250 ms have passed without a correction the burst is over and the budget is
    // fresh again - a plain counter that never reset disarmed the pin after a
    // few crossings, which is exactly how one round trip still ended up with the
    // doubled size.
    if (!m_lastSizeCorrection.isValid() ||
        m_lastSizeCorrection.elapsed() > 250) {
        m_sizeCorrections = 0;
    }
    if (++m_sizeCorrections > 8) {
        PINTRACE(QStringLiteral("applyIntendedSize giving up, corrections=%1")
                .arg(m_sizeCorrections));
        return;
    }
    m_lastSizeCorrection.restart();
    // Only the size is asserted; the position stays where the platform (or the
    // drag) put the window.
    m_sizeWriter = "applyIntendedSize";
    m_fixingSize = true;
    setGeometry(QRect(pos(), target));
    m_fixingSize = false;
    PINTRACE(QStringLiteral("applyIntendedSize applied %1 observed=%2 n=%3")
            .arg(geoText(target), geoText(announced))
            .arg(m_sizeCorrections));
}

void PinWidget::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    PINTRACE(QStringLiteral("showEvent"));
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
    PINTRACE(QStringLiteral("moveEvent %1 -> %2")
            .arg(geoText(event->oldPos()), geoText(event->pos())));
    trackScreen();
    PINTRACE(QStringLiteral("moveEvent done"));
}

bool PinWidget::event(QEvent* event)
{
    switch (event->type()) {
        case QEvent::ScreenChangeInternal:
            PINTRACE(QStringLiteral("event ScreenChangeInternal"));
            trackScreen();
            break;
        case QEvent::DevicePixelRatioChange:
            PINTRACE(QStringLiteral("event DevicePixelRatioChange"));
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
        painter.fillRect(box, UiTheme::instance().panel);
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
    if (pinTraceEnabled()) {
        // The rectangles the frame really painted this time, plus the clip the
        // backing store handed over: if the picture is clipped while the window
        // is the right size, the difference shows up here.
        const QRect clip = painter.clipRegion().boundingRect();
        // The paint device is the backing store: its size in *pixels* and its
        // own ratio are what the picture is really composited into, and they can
        // disagree with the widget for a frame or for good after a DPI change.
        const QPaintDevice* device = painter.device();
        const QString deviceText =
          QStringLiteral("%1x%2@%3")
            .arg(device != nullptr ? device->width() : 0)
            .arg(device != nullptr ? device->height() : 0)
            .arg(device != nullptr ? device->devicePixelRatioF() : 0.0, 0, 'f',
                 2);
        PINTRACE(QStringLiteral(
                   "paint box=%1 pictureRect=%2 label=%3 clip=%4 surface=%5")
                .arg(geoText(box),
                     geoText(pictureRect),
                     geoText(m_label->geometry()),
                     geoText(clip),
                     deviceText));
    }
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
    UiTheme::instance().bindMenu(&contextMenu);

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
