// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "aiconversationwindow.h"

#include "ai/ailogging.h"
#include "ai/webview2host.h"
#include "utils/confighandler.h"
#include "utils/pathinfo.h"

#ifdef Q_OS_WIN
#define NOMINMAX
#include <shobjidl.h>
#include <windows.h>
#endif

#include <QAction>
#include <QCloseEvent>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMouseEvent>
#include <QPainter>
#include <QRect>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>

#include <memory>

namespace {
constexpr auto kGeometryKey = "conversationWindow/geometry";
constexpr auto kSizeKey = "conversationWindow/size";

// Opening size when nothing has been stored yet. Taken from the size the
// window was actually being used at (396x658 logical pixels, read back from the
// stored geometry); the old 420x520 opened visibly narrower than the user's
// habit. A settled size is stored under kSizeKey, so this is only the first-run
// fallback.
constexpr int kDefaultWindowWidth = 396;
constexpr int kDefaultWindowHeight = 658;

// Frameless window: the border band (kWindowMargin + kCornerRadius wide on
// the left, right and bottom) acts as the resize border. It has to stay free
// of child widgets, because the WebView2 page is a native window that would
// swallow the mouse events (and paint over any Qt widget hovering above it).
constexpr int kMinWindowWidth = 340;
constexpr int kMinWindowHeight = 260;

// Rounded card look: the window is transparent for this many pixels around the
// card, which is where the soft shadow is painted. Without the margin there is
// no room for a shadow outside the 1 px border.
constexpr int kWindowMargin = 5;
constexpr int kCornerRadius = 16;
// Distance from the window edge to the square content box (left/right/bottom).
// 21 px (kWindowMargin + kCornerRadius) looked too wide; 12 px keeps the box
// clear of the rounded corners without eating the page.
constexpr int kContentInset = 12;
constexpr int kContentInsetBottom = 14;
// The title bar sits inside the card, so the window's top border alone is only
// kWindowMargin tall. This many pixels of the bar's own top edge are handed
// back to the border, which makes the top strip as easy to grab as the others.
constexpr int kTopResizeBand = 4;
constexpr QColor kCardBorder(0xD9, 0xD9, 0xD9);

// Rounded pill that fills the toolbar row. The refresh button is added as a
// trailing QLineEdit action, so it sits inside the same rounded outline.
QString addressBarStyleSheet(const QPalette& pal)
{
    return QStringLiteral("QLineEdit {"
                          " border: 1px solid %1;"
                          " border-radius: 9px;"
                          " padding-left: 10px;"
                          " padding-right: 4px;"
                          " background: %2;"
                          "}"
                          "QLineEdit:focus { border: 1px solid %3; }")
      .arg(pal.color(QPalette::Mid).name(),
           pal.color(QPalette::Base).name(),
           pal.color(QPalette::Highlight).name());
}

// The window is frameless, so the title bar has to move it by hand. Children
// (the buttons) get their own clicks; everything else starts a system move,
// which keeps the snap/aero behaviour Windows gives a real title bar.
class TitleBar : public QWidget
{
public:
    explicit TitleBar(AiConversationWindow* window)
      : QWidget(window)
      , m_window(window)
    {
        // The bar has no press to hand out when the cursor only passes over it,
        // but it shows the vertical resize cursor for the strip that belongs to
        // the window's top border.
        setMouseTracking(true);
    }

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            // The very top strip of the bar is the window's top border: drag it
            // and the window grows/shrinks instead of moving.
            if (event->position().y() < kTopResizeBand && m_window != nullptr &&
                m_window->beginResize(AiConversationWindow::ResizeTop,
                                      event->globalPosition().toPoint())) {
                m_resizing = true;
                event->accept();
                return;
            }
            if (QWindow* handle = window()->windowHandle()) {
                handle->startSystemMove();
            }
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (m_resizing) {
            m_window->dragResizeTo(event->globalPosition().toPoint());
            event->accept();
            return;
        }
        if (event->position().y() < kTopResizeBand) {
            setCursor(Qt::SizeVerCursor);
        } else {
            unsetCursor();
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (m_resizing && event->button() == Qt::LeftButton) {
            m_resizing = false;
            m_window->endResize();
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void leaveEvent(QEvent* event) override
    {
        if (!m_resizing) {
            unsetCursor();
        }
        QWidget::leaveEvent(event);
    }

private:
    AiConversationWindow* m_window = nullptr;
    bool m_resizing = false;
};

// The icons are white SVG artwork from the capture toolbar; tint them so they
// read on the title bar and turn green while pinned.
QPixmap tintedPixmap(const QString& path, const QColor& color, int extent)
{
    QPixmap pixmap = QIcon(path).pixmap(extent, extent);
    if (pixmap.isNull()) {
        return pixmap;
    }
    QPainter painter(&pixmap);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pixmap.rect(), color);
    return pixmap;
}

// Hand-drawn minimize / maximize / restore / close glyphs: QStyle's standard
// pixmaps follow the system theme and turn invisible on some palettes.
QPixmap windowGlyph(int kind, const QColor& color)
{
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(color, 1.4);
    pen.setCapStyle(Qt::RoundCap);
    painter.setPen(pen);
    switch (kind) {
        case 0: // minimize
            painter.drawLine(QPointF(3.5, 8.5), QPointF(12.5, 8.5));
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
} // namespace

AiConversationWindow::AiConversationWindow(QWidget* parent)
  : QWidget(parent)
{
    setWindowTitle(tr("AIShot AI Chat"));
    // Frameless: the pin/minimize/close buttons have to live in one row, and a
    // widget cannot be placed inside the native title bar. The always-on-top
    // state is a z-order bit (see applyOnTop()), never a Qt window flag - a
    // flag toggle re-creates the HWND and that is exactly the bug that made
    // this window disappear for good.
#ifdef Q_OS_WIN
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
#else
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint |
                   Qt::WindowStaysOnTopHint);
#endif
    // The rounded card, its 1 px border and the shadow are painted by hand (see
    // paintEvent), so the pixels outside the rounded rectangle have to stay
    // transparent instead of being filled with the window colour.
    //
    // AISHOT_OPAQUE_FRAME is a measurement-only escape hatch: it builds the
    // same window without the layered frame so the page's frame rate can be
    // compared A/B on one binary. It is never set in normal operation.
    m_opaqueFrame = qEnvironmentVariableIsSet("AISHOT_OPAQUE_FRAME");
    if (!m_opaqueFrame) {
        setAttribute(Qt::WA_TranslucentBackground, true);
    }
    // Size is a user preference: the last settled size wins, the constant is
    // only the first-run fallback. Position is not - placeBeside() decides it
    // for every capture, and restoreGeometry() overrides it when it exists.
    QSize defaultSize = storedSize();
    if (defaultSize.isEmpty()) {
        defaultSize = QSize(kDefaultWindowWidth, kDefaultWindowHeight);
    }
    defaultSize = defaultSize.expandedTo(QSize(kMinWindowWidth, kMinWindowHeight));
    m_userSize = defaultSize;
    resize(defaultSize);
    QScreen* primaryScreen = QGuiApplication::primaryScreen();
    if (primaryScreen != nullptr) {
        const QRect available = primaryScreen->availableGeometry();
        move(available.center() -
             QPoint(defaultSize.width() / 2, defaultSize.height() / 2));
    }
    setMinimumSize(kMinWindowWidth, kMinWindowHeight);
    // Needed for the border cursor to follow the mouse without a button held.
    setMouseTracking(true);

    m_tabs = new QTabWidget(this);
    m_tabs->setMovable(true);
    // Close buttons are enabled globally and then removed from every fixed tab
    // (DeepSeek / Doubao). Only user-opened browsing tabs keep theirs: the AI
    // pages must never be closable, their conversations are the product.
    m_tabs->setTabsClosable(true);
    m_tabBar = m_tabs->findChild<QTabBar*>();
    if (m_tabBar) {
        // A drag is the user choosing the new default: the leftmost provider
        // tab is always the send target, so persist the new order too (the
        // next launch registers that provider first).
        connect(m_tabBar, &QTabBar::tabMoved, this, [this](int, int) {
            const QString leftmost = defaultWebProviderId();
            if (!leftmost.isEmpty() &&
                ConfigHandler().defaultAiProvider() != leftmost) {
                ConfigHandler().setDefaultAiProvider(leftmost);
            }
        });
    }

    auto* layout = new QVBoxLayout(this);
    m_rootLayout = layout;
    layout->setContentsMargins(kWindowMargin,
                               kWindowMargin,
                               kWindowMargin,
                               kWindowMargin);
    layout->setSpacing(0);
    layout->addWidget(buildTitleBar());

    // The content is inset kContentInset (left/right) and kContentInsetBottom
    // from the window edge (12/12/14 px, settled by the user 2026-11-15; 21 px
    // was too wide). The root layout already eats kWindowMargin, so the row
    // only adds the remainder. Keep these insets and the resize hot zones in
    // resizeEdgesAt() in sync.
    auto* contentRow = new QHBoxLayout();
    contentRow->setContentsMargins(kContentInset - kWindowMargin,
                                   0,
                                   kContentInset - kWindowMargin,
                                   kContentInsetBottom - kWindowMargin);
    contentRow->setSpacing(0);
    contentRow->addWidget(m_tabs);
    layout->addLayout(contentRow, 1);

    connect(m_tabs, &QTabWidget::currentChanged, this,
            &AiConversationWindow::onTabChanged);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this,
            &AiConversationWindow::closeTabAt);

    // One timer drives every loading spinner; it stops as soon as no tab is
    // loading so an idle window costs nothing.
    m_spinnerTimer = new QTimer(this);
    m_spinnerTimer->setInterval(80);
    connect(m_spinnerTimer, &QTimer::timeout, this,
            &AiConversationWindow::refreshSpinner);

    restoreGeometry();

#ifdef Q_OS_WIN
    // Create the native window now and mark it top-most as a z-order bit, so
    // the very first show is already correct and no Qt flag is involved.
    applyOnTop(m_pinned);
    enableTaskbarClickToggle();
#endif
}

QWidget* AiConversationWindow::buildTitleBar()
{
    const QPalette pal = palette();
    auto* bar = new TitleBar(this);
    bar->setObjectName(QStringLiteral("aiTitleBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    bar->setFixedHeight(32);
    // Transparent on purpose: the window paints the rounded card behind it, and
    // an opaque rectangle here would square off the top corners.
    bar->setStyleSheet(
      QStringLiteral("QWidget#aiTitleBar { background: transparent; }"));

    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(10, 0, 4, 0);
    row->setSpacing(2);

    m_titleLabel = new QLabel(tr("AIShot AI Chat"), bar);
    m_titleLabel->setStyleSheet(
      QStringLiteral("color: %1; background: transparent;")
        .arg(pal.color(QPalette::WindowText).name()));
    row->addWidget(m_titleLabel);
    row->addStretch(1);

    const QString buttonStyle =
      QStringLiteral("QToolButton { border: 0; border-radius: 5px;"
                     " background: transparent; }"
                     "QToolButton:hover { background: %1; }"
                     "QToolButton:pressed { background: %2; }")
        .arg(pal.color(QPalette::Midlight).name(),
             pal.color(QPalette::Mid).name());

    auto makeButton = [&](const QPixmap& icon, const QString& tip) {
        auto* button = new QToolButton(bar);
        button->setIcon(QIcon(icon));
        button->setIconSize(QSize(16, 16));
        button->setFixedSize(30, 24);
        button->setToolTip(tip);
        button->setCursor(Qt::ArrowCursor);
        button->setFocusPolicy(Qt::NoFocus);
        button->setStyleSheet(buttonStyle);
        return button;
    };

    // Pin first, then minimize, then close: the pin sits immediately left of
    // the minimize button, exactly like the rest of the title-bar controls.
    m_pinButton = makeButton(QPixmap(), QString());
    m_pinButton->setObjectName(QStringLiteral("pinButton"));
    m_pinButton->setCheckable(true);
    m_pinButton->setChecked(m_pinned);
    m_minButton = makeButton(windowGlyph(0, pal.color(QPalette::WindowText)),
                             tr("Minimize"));
    m_minButton->setObjectName(QStringLiteral("minButton"));
    m_maxButton = makeButton(windowGlyph(1, pal.color(QPalette::WindowText)),
                             tr("Maximize"));
    m_maxButton->setObjectName(QStringLiteral("maxButton"));
    m_closeButton =
      makeButton(windowGlyph(3, pal.color(QPalette::WindowText)), tr("Close"));
    m_closeButton->setObjectName(QStringLiteral("closeButton"));

    row->addWidget(m_pinButton);
    row->addWidget(m_minButton);
    row->addWidget(m_maxButton);
    row->addWidget(m_closeButton);

    connect(m_pinButton, &QToolButton::toggled, this,
            &AiConversationWindow::togglePin);
    connect(m_minButton, &QToolButton::clicked, this, &QWidget::showMinimized);
    connect(m_maxButton, &QToolButton::clicked, this,
            &AiConversationWindow::toggleMaximize);
    connect(m_closeButton, &QToolButton::clicked, this, &QWidget::close);

    updatePinButton();
    updateMaxButton();
    return bar;
}

void AiConversationWindow::updateMaxButton()
{
    if (m_maxButton == nullptr) {
        return;
    }
    const QColor color = palette().color(QPalette::WindowText);
    m_maxButton->setIcon(QIcon(windowGlyph(m_maximized ? 2 : 1, color)));
    m_maxButton->setToolTip(m_maximized ? tr("Restore") : tr("Maximize"));
}

void AiConversationWindow::toggleMaximize()
{
    if (!m_maximized) {
        m_restoreGeometry = geometry();
        m_maximized = true;
        QScreen* screen = QGuiApplication::screenAt(frameGeometry().center());
        if (screen == nullptr) {
            screen = QGuiApplication::primaryScreen();
        }
        if (screen != nullptr) {
            // Not showMaximized(): a frameless window without WS_THICKFRAME is
            // maximized to the whole monitor by Windows, taskbar included.
            setGeometry(screen->availableGeometry());
        }
    } else {
        m_maximized = false;
        if (m_restoreGeometry.isValid()) {
            setGeometry(m_restoreGeometry);
            // Back to the size the window had before maximizing; that is a
            // size the user chose, so it becomes the stored default again
            // (saveGeometry() alone only ran on close, which never happens).
            persistSize();
        }
    }
    updateCardMargins();
    update();
    updateMaxButton();
}

void AiConversationWindow::updatePinButton()
{
    if (m_pinButton == nullptr) {
        return;
    }
    const QColor color = m_pinned ? QColor(0x35, 0xc7, 0x59)
                                  : palette().color(QPalette::WindowText);
    QPixmap icon =
      tintedPixmap(PathInfo::whiteIconPath() + QStringLiteral("pin.svg"),
                   color,
                   16);
    if (icon.isNull()) {
        // Never leave the button blank if the SVG is missing.
        icon = QPixmap(16, 16);
        icon.fill(Qt::transparent);
        QPainter painter(&icon);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawEllipse(QRectF(3, 3, 10, 10));
    }
    m_pinButton->setIcon(QIcon(icon));
    m_pinButton->setToolTip(m_pinned ? tr("Always on top: on")
                                     : tr("Always on top: off"));
}

void AiConversationWindow::releaseForegroundActivation()
{
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    if (::GetForegroundWindow() != hwnd) {
        return;
    }
    // Do NOT use SW_HIDE to give the focus back: hiding the host HWND kills the
    // WebView2 renderers for good. Moving the foreground to the shell window is
    // enough to stop this window from eating keystrokes.
    if (::SetForegroundWindow(::GetShellWindow())) {
        AiLog::info(
          QStringLiteral("released foreground activation (parked/dismissed)"));
    } else {
        AiLog::warn(QStringLiteral("SetForegroundWindow(shell) failed"));
    }
#else
    clearFocus();
#endif
}

void AiConversationWindow::parkOffscreen()
{
    // Done before the m_parked early-return on purpose: a window that is
    // already offscreen can still hold foreground activation (that is exactly
    // the state after Escape/close), and it would keep swallowing keys.
    releaseForegroundActivation();

    if (m_parked) {
        return;
    }
    m_savedPos = pos();
    m_parked = true;
    ++m_parkGeneration;

    QRect virt(0, 0, 1920, 1080);
    if (QScreen* screen = QGuiApplication::primaryScreen()) {
        virt = screen->virtualGeometry();
    }
    // Fully outside every monitor. The window stays WS_VISIBLE: no hideEvent,
    // no IsVisible transition, no renderer backgrounding. This is what keeps
    // the second screenshot behaving exactly like the first one.
    move(virt.left() - width() - 200, virt.top() - height() - 200);
    AiLog::info(QStringLiteral("parkOffscreen: pos=(%1,%2) virtual=(%3,%4)")
                  .arg(pos().x())
                  .arg(pos().y())
                  .arg(virt.left())
                  .arg(virt.top()));
    notifyWebViewsHostMoved();
}

void AiConversationWindow::notifyWebViewsHostMoved()
{
    // The top-level window moved but the embedded controls kept their bounds,
    // so every WebView2 has to be told or it keeps compositing for the old
    // screen position and comes back blank. Browsing tabs host a WebView2 too.
    for (auto it = m_webTabs.constBegin(); it != m_webTabs.constEnd(); ++it) {
        WebTab* tab = it.value();
        if (tab && tab->webView) {
            tab->webView->notifyHostMoved();
        }
    }
    for (WebTab* tab : m_browserTabs) {
        if (tab->webView) {
            tab->webView->notifyHostMoved();
        }
    }
}

bool AiConversationWindow::dismiss()
{
    if (m_dismissed) {
        return false;
    }
    m_dismissed = true;
    // Nobody is looking at any of these pages now: let Chromium reclaim what it
    // can. The pages themselves stay alive (no IsVisible change, no teardown).
    applyMemoryTargets();
    setTaskbarEntryVisible(false);
    parkOffscreen();
    AiLog::info(
      QStringLiteral("AiConversationWindow dismissed (taskbar entry removed)"));
    return true;
}

bool AiConversationWindow::isOpen() const
{
    // A parked window (offscreen because a capture is in progress) still counts
    // as open - that is exactly the state where Escape has to close it.
    return m_everShown && !m_dismissed;
}

bool AiConversationWindow::restoreFromOffscreen(quint64 generation)
{
    if (!m_parked) {
        return false;
    }
    // A destroyed() callback from an earlier capture can arrive late (e.g.
    // during the processEvents() that follows a new park). It carries the old
    // generation and must not undo the current park, or the window would be
    // moved back on screen before the desktop is grabbed.
    if (generation != 0 && generation != m_parkGeneration) {
        AiLog::debug(QStringLiteral("restoreFromOffscreen: stale generation %1 (current %2), ignored")
                       .arg(generation)
                       .arg(m_parkGeneration));
        return false;
    }
    if (m_dismissed) {
        // The user closed the window (X button or Escape) while it happened to
        // be parked for a capture. Honour that: keep it offscreen so the end
        // of the capture does not make it pop back up.
        AiLog::info(QStringLiteral(
          "restoreFromOffscreen: dismissed by user, staying offscreen"));
        return false;
    }
    m_parked = false;
    move(m_savedPos);
    AiLog::info(QStringLiteral("restoreFromOffscreen: pos=(%1,%2)")
                  .arg(pos().x())
                  .arg(pos().y()));
    notifyWebViewsHostMoved();
    // Coming back from the offscreen spot is the other moment a stale size can
    // surface: the window may have been parked on one monitor and be restored
    // on another one. Nothing here decides the position, only the size.
    enforceUserSize();
    return true;
}

void AiConversationWindow::setCaptureActive(bool active)
{
    if (m_captureActive == active) {
        return;
    }
    m_captureActive = active;
    AiLog::info(QStringLiteral("capture session: active=%1")
                  .arg(active ? QStringLiteral("true")
                              : QStringLiteral("false")));
    // On start the window is about to be parked, so the z-order does not matter
    // yet. On end, drop back to exactly what the pin button asks for.
    if (!active) {
        applyOnTop(m_pinned);
    }
}

void AiConversationWindow::registerWebProvider(const WebProvider& provider,
                                               bool leftmost)
{
    if (m_webTabs.contains(provider.id)) {
        return;
    }
    auto* tab = new WebTab;
    tab->provider = provider;
    tab->widget = new QWidget();

    auto* webLayout = new QVBoxLayout(tab->widget);
    webLayout->setContentsMargins(4, 4, 4, 4);
    webLayout->addWidget(buildWebToolbar(tab));
    setAddressText(tab, provider.url);

    // addTab()/insertTab() may emit currentChanged; suppress it so
    // registration does not look like a user tab switch (which would re-send
    // a screenshot).
    m_programmaticSwitch = true;
    const int index = leftmost
                        ? m_tabs->insertTab(0, tab->widget, provider.name)
                        : m_tabs->addTab(tab->widget, provider.name);
    m_programmaticSwitch = false;
    // Providers are permanent: strip the close button the tab bar just added.
    removeCloseButton(index);

    m_webTabs.insert(provider.id, tab);
    updateTabIcon(tab); // built-in badge until the page reports its favicon
}

QStringList AiConversationWindow::webProviderIds() const
{
    return m_webTabs.keys();
}

bool AiConversationWindow::hasWebProvider(const QString& providerId) const
{
    return m_webTabs.contains(providerId);
}

void AiConversationWindow::updateWebProviderName(const QString& providerId,
                                                 const QString& name)
{
    WebTab* tab = webTabForProvider(providerId);
    if (!tab || name.isEmpty() || tab->provider.name == name) {
        return;
    }
    tab->provider.name = name;
    const int index = m_tabs->indexOf(tab->widget);
    if (index >= 0) {
        m_tabs->setTabText(index, name);
        updateTabIcon(tab);
    }
}

void AiConversationWindow::removeWebProvider(const QString& providerId)
{
    WebTab* tab = webTabForProvider(providerId);
    if (!tab || !tab->provider.custom) {
        return; // built-in providers are permanent
    }
    AiLog::info(QStringLiteral("removeWebProvider: %1").arg(providerId));
    const QString folder = tab->provider.userDataFolder;
    const int index = m_tabs->indexOf(tab->widget);
    if (index >= 0) {
        // Removing a tab changes the current widget if it was selected; treat
        // that as a programmatic switch so no re-send is triggered.
        m_programmaticSwitch = true;
        m_tabs->removeTab(index);
        m_programmaticSwitch = false;
    }
    if (tab->webView) {
        tab->widget->layout()->removeWidget(tab->webView);
        delete tab->webView; // synchronous: releases its user data folder
        tab->webView = nullptr;
    }
    m_webTabs.remove(providerId);
    tab->widget->deleteLater();
    delete tab;
    if (!folder.isEmpty()) {
        QDir(folder).removeRecursively(); // best effort
    }
    applyMemoryTargets();
    updateSpinnerTimer();
}

void AiConversationWindow::rebuildWebView(const QString& providerId)
{
    rebuildWebView(webTabForProvider(providerId));
}

void AiConversationWindow::rebuildWebView(WebTab* tab)
{
    if (!tab) {
        return;
    }
    AiLog::info(QStringLiteral("rebuildWebView: %1").arg(tab->provider.id));
    if (tab->webView) {
        tab->widget->layout()->removeWidget(tab->webView);
        delete tab->webView; // synchronous: release the user data folder
        tab->webView = nullptr;
    }
    tab->favicon = QPixmap(); // the new page reports its own icon
    // A freshly (re)built host is not "loaded" until its navigation finishes;
    // a screenshot sent meanwhile waits for navigationCompleted and injects
    // from there instead of firing CDP into about:blank.
    tab->loaded = false;

    tab->webView = new WebView2Host(tab->provider.userDataFolder, tab->widget);
    static_cast<QVBoxLayout*>(tab->widget->layout())->addWidget(tab->webView, 1);

    attachWebViewSignals(tab);
}

void AiConversationWindow::attachWebViewSignals(WebTab* tab)
{
    if (!tab || !tab->webView) {
        return;
    }
    const QString providerId = tab->provider.id;

    connect(tab->webView, &WebView2Host::navigationStarted, this,
            [this, tab](const QString& url) {
                tab->loading = true;
                AiLog::info(QStringLiteral("tab loading: %1")
                              .arg(AiLog::safeUrl(url)));
                setAddressText(tab, url);
                updateTabIcon(tab);
                updateSpinnerTimer();
            });
    connect(tab->webView, &WebView2Host::navigationCompleted, this,
            [this, tab, providerId](const QString& url) {
                tab->loading = false;
                // A preloaded page counts as usable only now: sending while it
                // was still loading must wait for this event (Flameshot injects
                // from webNavigationCompleted), not fire CDP into an empty
                // document.
                tab->loaded = true;
                // A page that finished loading while nobody was looking goes
                // straight to LOW; the current, visible one stays NORMAL.
                applyMemoryTargets();
                setAddressText(tab, url);
                updateTabIcon(tab);
                updateSpinnerTimer();
                // Browsing tabs are not send targets: nothing listens to their
                // navigation. Emitting would make Flameshot try to inject into
                // a provider that does not exist.
                if (!tab->isExtra) {
                    emit webNavigationCompleted(providerId, url);
                }
            });
    connect(tab->webView, &WebView2Host::sourceChanged, this,
            [this, tab](const QString& url) {
                // SPA route change (DeepSeek/Doubao change the URL without a
                // full navigation). Never overwrite what the user is typing.
                setAddressText(tab, url);
            });
    connect(tab->webView, &WebView2Host::faviconChanged, this,
            [this, tab](const QPixmap& icon) {
                tab->favicon = icon;
                if (!tab->loading) {
                    updateTabIcon(tab);
                }
            });
    connect(tab->webView, &WebView2Host::newWindowRequested, this,
            [this](const QString& url) {
                // The page wanted a separate window (target="_blank",
                // window.open(), provider links). Keep it inside the app: a new
                // browsing tab, focused immediately.
                //
                // Deferred by one turn: this runs inside a WebView2 COM event
                // callback, and creating another environment/controller from
                // there is asking for re-entrancy trouble.
                AiLog::info(QStringLiteral("new window request -> in-app tab: %1")
                              .arg(AiLog::safeUrl(url)));
                QTimer::singleShot(0, this, [this, url]() {
                    openBrowserTab(url);
                });
            });
    connect(tab->webView, &WebView2Host::fileInjected, this,
            [this, providerId, tab](const QString& resultJson) {
                emit webFileInjected(providerId, resultJson);
                // "Send it for me" mode: the page's own Send control is
                // pressed once the image has settled. Failures do nothing -
                // the screenshot is still sitting in the composer, which is
                // exactly the old manual behaviour.
                const QJsonObject result =
                  QJsonDocument::fromJson(resultJson.toUtf8()).object();
                if (result.contains(QStringLiteral("error"))) {
                    return;
                }
                const QPointer<WebView2Host> host = tab->webView;
                if (host.isNull()) {
                    return;
                }
                // The question that travels with the screenshot. Typed a beat
                // after the injection so the site has finished attaching the
                // image and stopped re-rendering the composer. Wait for the
                // prompt ladder to finish (typed or verified failed) before
                // auto-send: a custom site can take a few fallback attempts.
                const QString prompt = ConfigHandler().aiScreenshotPrompt();
                if (prompt.isEmpty()) {
                    if (ConfigHandler().autoSendAiScreenshot()) {
                        QTimer::singleShot(700, host, [host]() {
                            if (!host.isNull()) {
                                host->autoSend();
                            }
                        });
                    }
                    return;
                }
                auto fired = std::make_shared<bool>(false);
                auto sendOnce = [host, fired]() {
                    if (*fired) {
                        return;
                    }
                    *fired = true;
                    if (host.isNull() || !ConfigHandler().autoSendAiScreenshot()) {
                        return;
                    }
                    QTimer::singleShot(350, host, [host]() {
                        if (!host.isNull()) {
                            host->autoSend();
                        }
                    });
                };
                auto conn = std::make_shared<QMetaObject::Connection>();
                *conn = connect(host,
                                &WebView2Host::promptInserted,
                                host,
                                [conn, sendOnce](bool) {
                                    QObject::disconnect(*conn);
                                    sendOnce();
                                });
                QTimer::singleShot(3000, host, [conn, sendOnce]() {
                    QObject::disconnect(*conn);
                    sendOnce();
                });
                QTimer::singleShot(250, host, [host, prompt]() {
                    if (!host.isNull()) {
                        host->insertPrompt(prompt);
                    }
                });
            });
}

void AiConversationWindow::runScriptForDiagnostic(const QString& script)
{
    WebTab* tab = webTabForWidget(m_tabs->currentWidget());
    if (tab && tab->webView) {
        tab->webView->executeScript(script);
    }
}

QWidget* AiConversationWindow::buildWebToolbar(WebTab* tab)
{
    auto* bar = new QWidget(tab->widget);
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);

    tab->address = new QLineEdit(bar);
    tab->address->setPlaceholderText(
      tr("Enter an address, or search with Bing"));
    tab->address->setClearButtonEnabled(false);
    tab->address->setMinimumHeight(26);
    tab->address->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    tab->address->setStyleSheet(addressBarStyleSheet(palette()));

    // The refresh button lives inside the rounded bar as a trailing action, so
    // the whole row reads as one control (Edge style). Its meaning is unchanged:
    // for a provider it rebuilds the page (the only path allowed to discard a
    // conversation), for a browsing tab it reloads the same URL.
    QAction* reload = tab->address->addAction(
      style()->standardIcon(QStyle::SP_BrowserReload),
      QLineEdit::TrailingPosition);
    reload->setToolTip(tr("Refresh"));
    connect(reload, &QAction::triggered, this, [this, tab]() {
        reloadWebTab(tab);
    });
    connect(tab->address, &QLineEdit::returnPressed, this, [this, tab]() {
        navigateFromAddressBar(tab);
    });

    row->addWidget(tab->address, 1);
    return bar;
}

AiConversationWindow::WebTab* AiConversationWindow::createBrowserTab(
  const QString& url,
  const QString& label)
{
    auto* tab = new WebTab;
    tab->isExtra = true;
    tab->loading = true;
    tab->provider.id = QStringLiteral("browse-%1").arg(++m_browserSeq);
    tab->provider.name = label;
    tab->provider.url = url;
    tab->provider.userDataFolder =
      browserProfileFolder(tab->provider.id);
    tab->widget = new QWidget();

    auto* layout = new QVBoxLayout(tab->widget);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(buildWebToolbar(tab));
    setAddressText(tab, url);

    // Put the page on screen BEFORE creating the controller. A WebView2 host
    // must be born inside a visible page; creating it in a background tab is
    // the kind of "it was never on screen" state INVARIANTS.md warns about.
    m_programmaticSwitch = true;
    const int index = m_tabs->addTab(tab->widget, label);
    m_tabs->setCurrentIndex(index);
    m_programmaticSwitch = false;

    m_browserTabs.append(tab);
    updateTabIcon(tab);

    rebuildWebView(tab);
    tab->loaded = true;
    tab->webView->navigate(url);
    updateSpinnerTimer();
    AiLog::info(QStringLiteral("browser tab opened: %1")
                  .arg(AiLog::safeUrl(url)));
    return tab;
}

void AiConversationWindow::openBrowserTab(const QString& url)
{
    if (url.isEmpty()) {
        return;
    }
    const QUrl parsed(url);
    const QString label =
      parsed.host().isEmpty() ? tr("New tab") : parsed.host();
    createBrowserTab(url, label);
}

void AiConversationWindow::setAddressText(WebTab* tab,
                                          const QString& url,
                                          bool force)
{
    if (!tab || !tab->address || url.isEmpty()) {
        return;
    }
    if (!force && tab->address->hasFocus()) {
        // Never fight the user for the text they are editing.
        return;
    }
    tab->address->setText(url);
    // setText() parks the cursor at the end, which makes QLineEdit scroll to
    // the tail of a long URL. Browsers show the beginning of the address.
    tab->address->setCursorPosition(0);
}

void AiConversationWindow::navigateFromAddressBar(WebTab* tab)
{
    if (!tab || !tab->address) {
        return;
    }
    const QString text = tab->address->text().trimmed();
    if (text.isEmpty()) {
        return;
    }

    QString target;
    if (text.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive) ||
        text.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
        target = text;
    } else {
        // Anything else is a search: Bing, the default engine in Edge.
        target = QStringLiteral("https://www.bing.com/search?q=") +
                 QString::fromLatin1(QUrl::toPercentEncoding(text));
    }
    AiLog::info(QStringLiteral("address bar: %1 -> %2")
                  .arg(text.left(60), AiLog::safeUrl(target)));
    // Always a new tab: the page the user was on (possibly a provider
    // conversation) must stay exactly as it was.
    openBrowserTab(target);

    // The page that was being typed in keeps its own URL in the bar. Force it:
    // the user pressed Enter, so the bar may still hold focus and the typed
    // text even though the page is now in the background.
    setAddressText(tab,
                   tab->webView ? tab->webView->currentUrl() : QString(),
                   true);
}

void AiConversationWindow::reloadWebTab(WebTab* tab)
{
    if (!tab) {
        return;
    }
    if (!tab->isExtra) {
        // Providers keep the historical behaviour of the Refresh button: a full
        // rebuild (the only path allowed to discard that page's conversation).
        reopenWebProvider(tab->provider.id);
        return;
    }
    const QString url =
      tab->webView ? tab->webView->currentUrl() : tab->provider.url;
    AiLog::info(QStringLiteral("browser tab reload: %1")
                  .arg(AiLog::safeUrl(url)));
    tab->loading = true;
    updateTabIcon(tab);
    updateSpinnerTimer();
    rebuildWebView(tab);
    tab->loaded = true;
    tab->webView->navigate(url.isEmpty() ? tab->provider.url : url);
}

void AiConversationWindow::updateTabIcon(WebTab* tab)
{
    if (!tab || !m_tabBar) {
        return;
    }
    const int index = m_tabs->indexOf(tab->widget);
    if (index < 0) {
        return;
    }
    if (tab->loading) {
        m_tabs->setTabIcon(index, QIcon(spinnerFrame(m_spinnerFrame)));
        return;
    }
    if (!tab->favicon.isNull()) {
        m_tabs->setTabIcon(index, QIcon(tab->favicon));
        return;
    }
    m_tabs->setTabIcon(index, fallbackTabIcon(tab));
}

void AiConversationWindow::updateSpinnerTimer()
{
    if (!m_spinnerTimer) {
        return;
    }
    bool anyLoading = false;
    for (auto it = m_webTabs.constBegin(); it != m_webTabs.constEnd(); ++it) {
        if (it.value()->loading) {
            anyLoading = true;
            break;
        }
    }
    for (WebTab* tab : m_browserTabs) {
        if (tab->loading) {
            anyLoading = true;
            break;
        }
    }
    if (anyLoading && !m_spinnerTimer->isActive()) {
        m_spinnerTimer->start();
    } else if (!anyLoading && m_spinnerTimer->isActive()) {
        m_spinnerTimer->stop();
    }
}

void AiConversationWindow::refreshSpinner()
{
    ++m_spinnerFrame;
    for (auto it = m_webTabs.constBegin(); it != m_webTabs.constEnd(); ++it) {
        if (it.value()->loading) {
            updateTabIcon(it.value());
        }
    }
    for (WebTab* tab : m_browserTabs) {
        if (tab->loading) {
            updateTabIcon(tab);
        }
    }
}

QPixmap AiConversationWindow::spinnerFrame(int frame) const
{
    // 12-frame arc, 30 degrees per tick: the tab tells the user "this page is
    // still loading" without a second window or a movie file.
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(palette().color(QPalette::Text), 2.0);
    pen.setCapStyle(Qt::RoundCap);
    painter.setPen(pen);
    painter.drawArc(QRectF(2, 2, 12, 12), -(frame % 12) * 30 * 16, 250 * 16);
    return pixmap;
}

QIcon AiConversationWindow::fallbackTabIcon(const WebTab* tab) const
{
    if (tab->isExtra) {
        // A browsing tab whose page never reported a favicon.
        return style()->standardIcon(QStyle::SP_DirIcon);
    }
    const bool doubao = tab->provider.id == QStringLiteral("doubao");
    const QColor color = doubao ? QColor(0x1f, 0x23, 0x29)   // Doubao dark
                                : QColor(0x4d, 0x6b, 0xfe);  // DeepSeek blue
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawEllipse(0, 0, 16, 16);
    painter.setPen(Qt::white);
    QFont font = painter.font();
    font.setPixelSize(doubao ? 9 : 10);
    font.setBold(true);
    painter.setFont(font);
    painter.drawText(pixmap.rect(),
                     Qt::AlignCenter,
                     doubao ? QStringLiteral("豆") : QStringLiteral("D"));
    return QIcon(pixmap);
}

void AiConversationWindow::removeCloseButton(int index)
{
    if (m_tabBar && index >= 0) {
        // The tab bar takes ownership of the button and deletes it here.
        m_tabBar->setTabButton(index, QTabBar::RightSide, nullptr);
    }
}

QString AiConversationWindow::browserProfileFolder(const QString& id) const
{
    const QString base = QStandardPaths::writableLocation(
      QStandardPaths::AppLocalDataLocation);
    // One isolated profile per browsing tab (WebView2 allows a single
    // environment per folder). The pid keeps two app instances from colliding;
    // Flameshot::initAi() wipes the whole directory on the next start, so these
    // never accumulate.
    return base + QStringLiteral("/webview/tabs/%1-%2")
                    .arg(QCoreApplication::applicationPid())
                    .arg(id);
}

void AiConversationWindow::closeTabAt(int index)
{
    QWidget* page = m_tabs->widget(index);
    WebTab* tab = webTabForWidget(page);
    if (!tab || !tab->isExtra) {
        // Fixed tabs have no close button; ignore defensive calls.
        return;
    }
    AiLog::info(QStringLiteral("browser tab closed: %1").arg(tab->provider.id));
    const QString folder = tab->provider.userDataFolder;

    m_programmaticSwitch = true;
    m_tabs->removeTab(index);
    m_programmaticSwitch = false;

    if (tab->webView) {
        tab->widget->layout()->removeWidget(tab->webView);
        delete tab->webView; // synchronous: releases the profile folder
        tab->webView = nullptr;
    }
    m_browserTabs.removeAll(tab);
    page->deleteLater();
    delete tab;

    // Best effort: a folder still locked by a dying browser process only wastes
    // disk, and the next start removes the whole tabs directory anyway.
    QDir(folder).removeRecursively();
    updateSpinnerTimer();
}

void AiConversationWindow::closeLastBrowserTab()
{
    if (m_browserTabs.isEmpty()) {
        return;
    }
    WebTab* tab = m_browserTabs.last();
    const int index = m_tabs->indexOf(tab->widget);
    if (index >= 0) {
        closeTabAt(index);
    }
}

QString AiConversationWindow::currentUrl() const
{
    const QWidget* page = m_tabs->currentWidget();
    for (auto it = m_webTabs.constBegin(); it != m_webTabs.constEnd(); ++it) {
        if (it.value()->widget == page) {
            return it.value()->webView ? it.value()->webView->currentUrl()
                                       : it.value()->provider.url;
        }
    }
    for (WebTab* tab : m_browserTabs) {
        if (tab->widget == page) {
            return tab->webView ? tab->webView->currentUrl()
                                : tab->provider.url;
        }
    }
    return QString();
}

bool AiConversationWindow::captureChromeTo(const QString& filePath)
{
    const QPixmap pixmap = grab();
    if (pixmap.isNull()) {
        return false;
    }
    const bool ok = pixmap.save(filePath, "PNG");
    AiLog::info(QStringLiteral("captureChromeTo: %1 (%2x%3)")
                  .arg(ok ? "saved" : "FAILED")
                  .arg(pixmap.width())
                  .arg(pixmap.height()));
    return ok;
}

void AiConversationWindow::openWebProvider(const QString& providerId)
{
    WebTab* tab = webTabForProvider(providerId);
    if (!tab) {
        return;
    }
    AiLog::info(QStringLiteral("openWebProvider: %1, webView=%2, loaded=%3")
              .arg(providerId)
              .arg(tab->webView ? "exists" : "null")
              .arg(tab->loaded ? "true" : "false"));
    // NEVER re-navigate an already loaded page. The conversation on that page
    // is the product's core value: the user keeps chatting about earlier
    // screenshots across multiple captures. Only the very first open (or an
    // explicit Refresh click) may create/navigate a page.
    if (!tab->webView) {
        // A WebView2 host must be born inside a visible page: switch to the
        // tab and map the window before creating the controller. This matters
        // for custom providers added while the app is running (not preloaded).
        switchToProvider(providerId);
        showForRequest();
        rebuildWebView(providerId);
        tab->webView->navigate(tab->provider.url);
        return;
    }
    switchToProvider(providerId);
    showForRequest();
}

void AiConversationWindow::applyMemoryTargets()
{
    if (!ConfigHandler().trimInactiveWebMemory()) {
        return;
    }
    // "In use" means the user can actually see it. A capture-time park does not
    // count: the current tab is exactly where the next screenshot will land, so
    // it stays NORMAL and never has to wake up mid-send.
    const bool onScreen = isVisible() && !m_dismissed;
    const WebTab* current = webTabForWidget(m_tabs->currentWidget());
    const auto apply = [&](WebTab* tab) {
        if (tab != nullptr && tab->webView != nullptr) {
            tab->webView->setMemoryUsageTargetLevel(!(onScreen && tab == current));
        }
    };
    for (auto it = m_webTabs.constBegin(); it != m_webTabs.constEnd(); ++it) {
        apply(it.value());
    }
    for (WebTab* tab : m_browserTabs) {
        apply(tab);
    }
}

void AiConversationWindow::preloadWebProviders()
{
    if (!ConfigHandler().preloadAiWeb()) {
        AiLog::info(QStringLiteral("preload: disabled by config"));
        return;
    }
    const QString firstId = defaultWebProviderId();
    if (firstId.isEmpty()) {
        return;
    }
    if (isVisible() && !m_parked) {
        return; // on screen: the normal open path owns these pages
    }

    // Send target first (that is what a capture needs), then the rest: loading
    // the other provider now makes switching tabs instant as well. Both live in
    // their own WebView2 environment (separate user data folder, separate login
    // state), so this is two process trees, not one.
    QStringList order{ firstId };
    for (auto it = m_webTabs.constBegin(); it != m_webTabs.constEnd(); ++it) {
        if (it.key() != firstId) {
            order << it.key();
        }
    }

    bool windowMapped = isVisible();
    for (const QString& providerId : order) {
        WebTab* tab = webTabForProvider(providerId);
        if (tab == nullptr || tab->webView != nullptr) {
            continue; // already warm
        }
        if (!windowMapped) {
            // Order matters: park first (that is where the window is going to
            // live), then map it. The host HWND is therefore created outside
            // every monitor and never transitions visible -> hidden, which is
            // the white-screen trigger. Showing without activation keeps the
            // keyboard focus in whatever the user is actually doing.
            parkOffscreen();
            const bool noActivate =
              testAttribute(Qt::WA_ShowWithoutActivating);
            setAttribute(Qt::WA_ShowWithoutActivating, true);
            show();
            setAttribute(Qt::WA_ShowWithoutActivating, noActivate);
            // No taskbar button for a window the user has not opened yet.
            setTaskbarEntryVisible(false);
            // Behave like a window the user closed: a plain capture (one that
            // ends without an AI request) must not pop this page up on screen,
            // because restoreFromOffscreen() honours m_dismissed.
            // showForRequest() clears the flag the moment somebody actually
            // asks for the window.
            m_dismissed = true;
            windowMapped = true;
        }
        AiLog::info(QStringLiteral("preload: %1 starts loading offscreen")
                      .arg(providerId));
        // Creating the host spins up the WebView2 environment and the renderer;
        // navigate() then starts the page load. `loaded` stays false until the
        // navigation completes, so a capture that arrives during the warm-up
        // takes the "first load" path and injects after navigationCompleted
        // instead of firing CDP at a page that is not there yet.
        //
        // A non-current tab is a supported state: its page widget is hidden by
        // QTabWidget and WebView2Host::hideEvent deliberately leaves the
        // controller visible, exactly like a tab the user switched away from.
        rebuildWebView(tab);
        tab->webView->navigate(tab->provider.url);
    }
}

void AiConversationWindow::switchToProvider(const QString& providerId)
{
    WebTab* tab = webTabForProvider(providerId);
    if (!tab) {
        return;
    }
    // Suppress webProviderSwitched for programmatic tab changes so they don't
    // trigger a spurious re-send.
    m_programmaticSwitch = true;
    m_tabs->setCurrentWidget(tab->widget);
    m_programmaticSwitch = false;
    // The tab that just became current must be awake before it is composited.
    applyMemoryTargets();
}

QString AiConversationWindow::webProviderIdForWidget(
  const QWidget* widget) const
{
    for (auto it = m_webTabs.constBegin(); it != m_webTabs.constEnd(); ++it) {
        if (it.value()->widget == widget) {
            return it.key();
        }
    }
    return QString();
}

void AiConversationWindow::reopenWebProvider(const QString& providerId)
{
    AiLog::info(QStringLiteral("reopenWebProvider (explicit only): %1")
                  .arg(providerId));
    WebTab* tab = webTabForProvider(providerId);
    if (!tab) {
        return;
    }
    // This DESTROYS the current conversation on the page. It exists only as a
    // manual recovery action for the user; no automatic code path may call it.
    rebuildWebView(providerId);
    tab->webView->navigate(tab->provider.url);
    switchToProvider(providerId);
    showForRequest();
}

bool AiConversationWindow::isProviderLoaded(const QString& providerId) const
{
    const WebTab* tab = m_webTabs.value(providerId, nullptr);
    return tab && tab->webView && tab->loaded;
}

void AiConversationWindow::injectWebFileTo(const QString& providerId,
                                           const QString& filePath)
{
    WebTab* tab = webTabForProvider(providerId);
    if (tab && tab->webView) {
        tab->webView->injectFile(filePath, tab->provider.custom);
    }
}

void AiConversationWindow::captureWebPageTo(const QString& providerId,
                                            const QString& filePath)
{
    WebTab* tab = webTabForProvider(providerId);
    if (tab && tab->webView) {
        tab->webView->capturePageTo(filePath);
    }
}

void AiConversationWindow::ensureWebProviderLoaded(const QString& providerId)
{
    WebTab* tab = webTabForProvider(providerId);
    if (!tab) {
        return;
    }
    if (!tab->webView || !tab->loaded) {
        openWebProvider(providerId);
        return;
    }
    switchToProvider(providerId);
}

void AiConversationWindow::injectWebFile(const QString& filePath)
{
    WebTab* tab = currentWebTab();
    if (tab && tab->webView) {
        tab->webView->injectFile(filePath, tab->provider.custom);
    }
}

void AiConversationWindow::reloadWeb()
{
    // This is the ONLY path that may discard a page's conversation: the user
    // explicitly clicked Refresh. Keep it as the single caller of
    // reopenWebProvider so no automatic code path can ever rebuild a page.
    const QString id = currentProviderId();
    if (id.isEmpty()) {
        return;
    }
    reopenWebProvider(id);
}

QString AiConversationWindow::defaultWebProviderId() const
{
    // The leftmost web-provider tab is the default send target. The user can
    // drag tabs (and choosing a default elsewhere moves it to the front), so
    // always read the current tab order rather than a fixed index. Browser
    // tabs are skipped: a screenshot is never sent to a page the user opened.
    for (int i = 0; i < m_tabs->count(); ++i) {
        const QString id = webProviderIdForWidget(m_tabs->widget(i));
        if (!id.isEmpty()) {
            return id;
        }
    }
    return QString();
}

void AiConversationWindow::setDefaultWebProvider(const QString& providerId)
{
    WebTab* tab = webTabForProvider(providerId);
    if (!tab || !m_tabBar) {
        return;
    }
    const int index = m_tabs->indexOf(tab->widget);
    if (index <= 0) {
        return; // already leftmost (or unknown)
    }
    // Move the tab itself so the default is always the first tab in the AI
    // window. tabMoved keeps the QStackedWidget pages in sync; the move is the
    // same operation as a user drag.
    m_tabBar->moveTab(index, 0);
}

QString AiConversationWindow::defaultTargetId() const
{
    // The leftmost provider tab. defaultWebProviderId() already skips
    // user-opened browsing tabs (they are not providers), so a screenshot can
    // never be sent to whatever page the user happens to be reading.
    return defaultWebProviderId();
}

void AiConversationWindow::activateWebProvider(const QString& providerId)
{
    switchToProvider(providerId);
}

AiConversationWindow::WebTab*
AiConversationWindow::webTabForProvider(const QString& providerId)
{
    return m_webTabs.value(providerId, nullptr);
}

AiConversationWindow::WebTab* AiConversationWindow::webTabForWidget(
  const QWidget* widget) const
{
    if (!widget) {
        return nullptr;
    }
    for (auto it = m_webTabs.constBegin(); it != m_webTabs.constEnd(); ++it) {
        if (it.value()->widget == widget) {
            return it.value();
        }
    }
    for (WebTab* tab : m_browserTabs) {
        if (tab->widget == widget) {
            return tab;
        }
    }
    return nullptr;
}

AiConversationWindow::WebTab* AiConversationWindow::currentWebTab()
{
    const QString id = currentProviderId();
    return id.isEmpty() ? nullptr : webTabForProvider(id);
}

QString AiConversationWindow::currentProviderId() const
{
    return webProviderIdForWidget(m_tabs->currentWidget());
}

int AiConversationWindow::tabIndexForProvider(const QString& providerId) const
{
    WebTab* tab = m_webTabs.value(providerId, nullptr);
    return tab ? m_tabs->indexOf(tab->widget) : -1;
}

void AiConversationWindow::onTabChanged(int index)
{
    AiLog::debug(QStringLiteral("onTabChanged: index=%1 programmatic=%2")
                  .arg(index)
                  .arg(m_programmaticSwitch ? "true" : "false"));
    if (m_programmaticSwitch || index < 0) {
        return;
    }
    // User clicked a tab: wake that page up before anything is painted.
    applyMemoryTargets();
    const QString id = webProviderIdForWidget(m_tabs->widget(index));
    if (!id.isEmpty()) {
        emit webProviderSwitched(id);
    }
}

void AiConversationWindow::showForRequest()
{
    // Any explicit request re-opens a dismissed window: the user asked for it.
    m_dismissed = false;
    // Before a single pixel is shown: the page that is about to be seen goes
    // back to NORMAL, the others stay trimmed.
    applyMemoryTargets();
    setTaskbarEntryVisible(true);
    const bool cameBackFromPark = restoreFromOffscreen();
    // Position is decided every time, never restored from the ini: the window
    // belongs next to the capture selection, and only its size is a user
    // preference. Done before show() so the window never appears at the old
    // stored spot first (restoreGeometry() moved it there).
    // Only the capture-triggered path moves the window: a stored geometry is
    // honoured otherwise, so a window the user dragged somewhere stays there
    // when opened from the tray.
    if (!m_besideAnchor.isNull()) {
        placeBeside(m_besideAnchor);
    }
    // show() only maps the window, it does NOT clear Qt::WindowMinimized
    // (ShowWindow(SW_SHOW) leaves a minimized window in the taskbar). A
    // minimized window therefore stayed minimized through AI 搜 and looked like
    // "the window no longer opens". showNormal() clears the state and restores
    // to the geometry restoreFromOffscreen() just put back.
    if (isMinimized()) {
        AiLog::info(QStringLiteral(
          "showForRequest: window was minimized, restoring it"));
        showNormal();
    } else {
        show();
    }
    raise();
    activateWindow();
    // show() maps the window with whatever size it currently has; if a monitor
    // change or a park/restore left that at the platform's suggestion, put the
    // user's size back before the screenshot is injected.
    enforceUserSize();
    // While a capture overlay is open this window has to join the top-most
    // band even with the pin off - the overlay is top-most itself, so a merely
    // "raised" window stays hidden behind it. setCaptureActive(false) restores
    // the pin state when the capture ends.
    applyOnTop(m_pinned || m_captureActive);
    if (cameBackFromPark) {
        // The window was off the desktop for a while; re-arm position, bounds
        // and foreground-tab state before the caller sends a screenshot.
        restoreWebViewSurfaces();
    }
    // Deliberately NO reload/navigate: the page and its conversation history
    // must survive across screenshots.
}

void AiConversationWindow::setBesideAnchor(const QRect& rect)
{
    AiLog::info(QStringLiteral("setBesideAnchor: (%1,%2 %3x%4) null=%5")
                  .arg(rect.x())
                  .arg(rect.y())
                  .arg(rect.width())
                  .arg(rect.height())
                  .arg(rect.isNull() ? "true" : "false"));
    m_besideAnchor = rect;
}

void AiConversationWindow::placeBeside(QRect anchor)
{
    AiLog::info(QStringLiteral("placeBeside: anchor=(%1,%2 %3x%4) null=%5 "
                               "parked=%6 pos=(%7,%8) size=%9x%10")
                  .arg(anchor.x())
                  .arg(anchor.y())
                  .arg(anchor.width())
                  .arg(anchor.height())
                  .arg(anchor.isNull() ? "true" : "false")
                  .arg(m_parked ? "true" : "false")
                  .arg(pos().x())
                  .arg(pos().y())
                  .arg(width())
                  .arg(height()));
    if (anchor.isNull() || m_parked) {
        AiLog::info(QStringLiteral("placeBeside: skipped"));
        return;
    }
    // One shot. The anchor belongs to the capture that produced it: once the
    // window has been put next to that selection, any later showForRequest()
    // (a provider tab the user clicks, a tray open, a chat event) must leave
    // the window where it is. Otherwise clicking DeepSeek while talking to
    // Doubao yanks the whole window back to an old selection.
    //
    // `anchor` is a copy precisely because of this line: the caller passes
    // m_besideAnchor, and clearing the member through a reference to it would
    // leave the rest of the function reading a null rect (that produced the
    // constant (11,0) - the top-left corner - for every capture).
    m_besideAnchor = QRect();
    QScreen* screen = QGuiApplication::screenAt(anchor.center());
    if (screen == nullptr) {
        screen = QGuiApplication::primaryScreen();
    }
    if (screen == nullptr) {
        return;
    }
    const QRect avail = screen->availableGeometry();
    constexpr int kGap = 12;
    const QSize sz = size();

    // Right of the selection first, then left, and when neither side fits
    // (a wide selection on a small screen) drop below it.
    int x = anchor.right() + kGap;
    int y = anchor.center().y() - sz.height() / 2;
    if (x + sz.width() > avail.right()) {
        x = anchor.left() - kGap - sz.width();
    }
    if (x < avail.left()) {
        x = anchor.right() - sz.width();
        y = anchor.bottom() + kGap;
    }
    const int maxX = qMax(avail.left(), avail.right() - sz.width() + 1);
    const int maxY = qMax(avail.top(), avail.bottom() - sz.height() + 1);
    x = qBound(avail.left(), x, maxX);
    y = qBound(avail.top(), y, maxY);
    AiLog::info(QStringLiteral("placeBeside: screen avail=(%1,%2 %3x%4) -> (%5,%6)")
                  .arg(avail.x())
                  .arg(avail.y())
                  .arg(avail.width())
                  .arg(avail.height())
                  .arg(x)
                  .arg(y));
    if (QPoint(x, y) == pos()) {
        AiLog::info(QStringLiteral("placeBeside: already there"));
        return;
    }
    move(x, y);
    // Top-level move: WebView2 only learns about it through this call.
    notifyWebViewsHostMoved();
}

void AiConversationWindow::togglePin(bool pinned)
{
    m_pinned = pinned;
    updatePinButton();
    AiLog::info(
      QStringLiteral("pin: always-on-top=%1 visible=%2")
        .arg(pinned ? QStringLiteral("true") : QStringLiteral("false"),
             isVisible() ? QStringLiteral("true") : QStringLiteral("false")));
    // Any click on the pin button means "I am done selecting": the capture
    // overlay must leave while this window stays. Emitted BEFORE the z-order
    // change so the overlay is already gone when the window drops below the
    // top-most band (otherwise the window would flicker away for a moment).
    emit pinToggled(pinned);
    applyOnTop(pinned);
}

void AiConversationWindow::applyOnTop(bool onTop)
{
#ifdef Q_OS_WIN
    auto* self = const_cast<AiConversationWindow*>(this);
    const HWND handle = reinterpret_cast<HWND>(self->winId());
    if (handle == nullptr) {
        return;
    }
    // HWND_NOTOPMOST keeps the window on screen and in place: it simply sinks
    // behind the next window the user activates.
    SetWindowPos(handle,
                 onTop ? HWND_TOPMOST : HWND_NOTOPMOST,
                 0,
                 0,
                 0,
                 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
#else
    setWindowFlag(Qt::WindowStaysOnTopHint, onTop);
#endif
}

bool AiConversationWindow::isAlwaysOnTop() const
{
#ifdef Q_OS_WIN
    auto* self = const_cast<AiConversationWindow*>(this);
    const HWND handle = reinterpret_cast<HWND>(self->winId());
    if (handle == nullptr) {
        return false;
    }
    return (GetWindowLongPtr(handle, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
#else
    return m_pinned;
#endif
}

void AiConversationWindow::enableTaskbarClickToggle()
{
#ifdef Q_OS_WIN
    auto* self = const_cast<AiConversationWindow*>(this);
    const HWND handle = reinterpret_cast<HWND>(self->winId());
    if (handle == nullptr) {
        return;
    }
    const LONG_PTR style = GetWindowLongPtr(handle, GWL_STYLE);
    if ((style & WS_MINIMIZEBOX) != 0) {
        return;
    }
    // Explorer turns a click on the taskbar button of the *foreground* window
    // into WM_SYSCOMMAND/SC_MINIMIZE, but only when the window carries
    // WS_MINIMIZEBOX. Qt::FramelessWindowHint strips that bit, so a click on
    // our taskbar button did nothing. The bit draws no frame of its own, so
    // the window stays frameless; WS_SYSMENU goes with it because Windows
    // treats the two as a pair.
    SetWindowLongPtr(handle, GWL_STYLE, style | WS_MINIMIZEBOX | WS_SYSMENU);
    AiLog::info(QStringLiteral("taskbar: click-to-minimize enabled (style=0x%1)")
                  .arg(static_cast<qulonglong>(
                         GetWindowLongPtr(handle, GWL_STYLE)),
                       0,
                       16));
#endif
}

void AiConversationWindow::restoreWebViewSurfaces()
{
    for (auto it = m_webTabs.constBegin(); it != m_webTabs.constEnd(); ++it) {
        WebTab* tab = it.value();
        if (tab && tab->webView) {
            tab->webView->restoreSurface();
        }
    }
    for (WebTab* tab : m_browserTabs) {
        if (tab->webView) {
            tab->webView->restoreSurface();
        }
    }
}

void AiConversationWindow::setTaskbarEntryVisible(bool visible)
{
    if (m_taskbarHidden == !visible) {
        return; // already in the requested state
    }
#ifdef Q_OS_WIN
    // The window is never hidden (that kills the embedded renderers), so
    // "closed" has to be simulated: keep it WS_VISIBLE off-screen and remove
    // its taskbar / Alt+Tab entry instead.
    ITaskbarList* taskbar = nullptr;
    if (FAILED(CoCreateInstance(CLSID_TaskbarList,
                                nullptr,
                                CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&taskbar))) ||
        !taskbar) {
        AiLog::warn(QStringLiteral("taskbar: CoCreateInstance failed"));
        return;
    }
    if (SUCCEEDED(taskbar->HrInit())) {
        const HWND hwnd = reinterpret_cast<HWND>(winId());
        if (visible) {
            taskbar->AddTab(hwnd);
        } else {
            taskbar->DeleteTab(hwnd);
        }
        m_taskbarHidden = !visible;
        AiLog::info(QStringLiteral("taskbar entry visible=%1")
                      .arg(visible ? "true" : "false"));
    }
    taskbar->Release();
#else
    m_taskbarHidden = !visible;
    Q_UNUSED(visible)
#endif
}

void AiConversationWindow::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QColor cardColor = palette().color(QPalette::Window);
    if (m_maximized || m_opaqueFrame) {
        // Maximized: the frame is the card, so no margin, no radius, no shadow.
        // Opaque diagnostic mode: no layered surface, so nothing can be shown
        // outside the rectangle anyway.
        painter.fillRect(rect(), cardColor);
        return;
    }

    const QRectF cardRect = QRectF(rect()).adjusted(kWindowMargin,
                                                    kWindowMargin,
                                                    -kWindowMargin,
                                                    -kWindowMargin);
    // Weak shadow: one 1 px stroke per pixel of the band, alpha rising towards
    // the card. Overlapping 2 px strokes were used when the band was wider;
    // at this width they pile up unevenly and leave a light seam against the
    // border, while single strokes tile the band and give a clean gradient
    // (~233 of 255 right next to the border, ~249 at the outer edge).
    painter.setBrush(Qt::NoBrush);
    for (int i = 1; i <= kWindowMargin; ++i) {
        // Half-pixel inset puts the stroke on the pixel just outside the card,
        // so the opaque card fill never eats half of it.
        painter.setPen(QPen(QColor(0, 0, 0, 6 + (kWindowMargin - i) * 4), 1.0));
        painter.drawRoundedRect(cardRect.adjusted(-i + 0.5,
                                                  -i + 0.5,
                                                  i - 0.5,
                                                  i - 0.5),
                                kCornerRadius + i,
                                kCornerRadius + i);
    }

    // Half-pixel inset so the 1 px border lands on exact device pixels.
    painter.setPen(QPen(kCardBorder, 1.0));
    painter.setBrush(cardColor);
    painter.drawRoundedRect(cardRect.adjusted(0.5, 0.5, -0.5, -0.5),
                            kCornerRadius,
                            kCornerRadius);
}

void AiConversationWindow::updateCardMargins()
{
    if (m_rootLayout == nullptr) {
        return;
    }
    const int margin = m_maximized ? 0 : kWindowMargin;
    m_rootLayout->setContentsMargins(margin, margin, margin, margin);
}

int AiConversationWindow::resizeEdgesAt(const QPoint& pos) const
{
    if (m_maximized || isFullScreen()) {
        return ResizeNone;
    }
    // The hot zone must cover the whole visible border band, which is as wide
    // as the content inset (kContentInset - see the layout above), or the
    // inner half of the band is dead to resizing.
    const QRect area = rect();
    int edges = ResizeNone;
    if (pos.x() < kContentInset) {
        edges |= ResizeLeft;
    } else if (pos.x() >= area.width() - kContentInset) {
        edges |= ResizeRight;
    }
    // The top band is only the card margin here: the title bar covers the rest,
    // and forwards its own first pixels through beginResize().
    if (pos.y() < kWindowMargin) {
        edges |= ResizeTop;
    }
    if (pos.y() >= area.height() - kContentInsetBottom) {
        edges |= ResizeBottom;
    }
    return edges;
}

void AiConversationWindow::applyResizeCursor(int edges)
{
    const bool left = (edges & ResizeLeft) != 0;
    const bool right = (edges & ResizeRight) != 0;
    const bool top = (edges & ResizeTop) != 0;
    const bool bottom = (edges & ResizeBottom) != 0;
    if ((left && top) || (right && bottom)) {
        // "\" diagonal: top-left and bottom-right corners.
        setCursor(Qt::SizeFDiagCursor);
    } else if ((right && top) || (left && bottom)) {
        // "/" diagonal: top-right and bottom-left corners.
        setCursor(Qt::SizeBDiagCursor);
    } else if (left || right) {
        setCursor(Qt::SizeHorCursor);
    } else if (top || bottom) {
        setCursor(Qt::SizeVerCursor);
    } else {
        unsetCursor();
    }
}

bool AiConversationWindow::beginResize(int edges, const QPoint& globalPos)
{
    if (edges == ResizeNone || m_maximized || isFullScreen()) {
        return false;
    }
    m_resizeEdges = edges;
    m_resizeStartGlobal = globalPos;
    m_resizeStartGeometry = geometry();
    return true;
}

void AiConversationWindow::dragResizeTo(const QPoint& globalPos)
{
    if (m_resizeEdges == ResizeNone) {
        return;
    }
    // Qt keeps the implicit mouse grab until the button is released, so these
    // events keep coming even when the cursor runs past the window edge.
    const QPoint delta = globalPos - m_resizeStartGlobal;
    QRect target = m_resizeStartGeometry;
    if (m_resizeEdges & ResizeLeft) {
        // Dragging the left edge moves the origin: the right edge must stay put.
        const int left = qMin(m_resizeStartGeometry.left() + delta.x(),
                              m_resizeStartGeometry.right() - kMinWindowWidth + 1);
        target.setLeft(left);
    } else if (m_resizeEdges & ResizeRight) {
        const int right = qMax(m_resizeStartGeometry.right() + delta.x(),
                               m_resizeStartGeometry.left() + kMinWindowWidth - 1);
        target.setRight(right);
    }
    if (m_resizeEdges & ResizeTop) {
        // Dragging the top edge moves the origin, the bottom edge stays put.
        const int top =
          qMin(m_resizeStartGeometry.top() + delta.y(),
               m_resizeStartGeometry.bottom() - kMinWindowHeight + 1);
        target.setTop(top);
    } else if (m_resizeEdges & ResizeBottom) {
        const int bottom = qMax(m_resizeStartGeometry.bottom() + delta.y(),
                                m_resizeStartGeometry.top() + kMinWindowHeight - 1);
        target.setBottom(bottom);
    }
    setGeometry(target);
}

void AiConversationWindow::endResize()
{
    if (m_resizeEdges == ResizeNone) {
        return;
    }
    m_resizeEdges = ResizeNone;
    applyResizeCursor(resizeEdgesAt(mapFromGlobal(QCursor::pos())));
    // The user just chose this size: store it as the default for next start.
    persistSize();
    // Dragging the left or top edge moved the top-level window: WebView2 only
    // learns about that through an explicit notification (see INVARIANTS.md -
    // skipping it leaves the page compositing for the old screen position).
    notifyWebViewsHostMoved();
}

void AiConversationWindow::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton &&
        beginResize(resizeEdgesAt(event->position().toPoint()),
                    event->globalPosition().toPoint())) {
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void AiConversationWindow::mouseMoveEvent(QMouseEvent* event)
{
    if (m_resizeEdges == ResizeNone) {
        applyResizeCursor(resizeEdgesAt(event->position().toPoint()));
        QWidget::mouseMoveEvent(event);
        return;
    }
    dragResizeTo(event->globalPosition().toPoint());
    event->accept();
}

void AiConversationWindow::mouseReleaseEvent(QMouseEvent* event)
{
    if (m_resizeEdges != ResizeNone && event->button() == Qt::LeftButton) {
        endResize();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void AiConversationWindow::leaveEvent(QEvent* event)
{
    if (m_resizeEdges == ResizeNone) {
        unsetCursor();
    }
    QWidget::leaveEvent(event);
}

bool AiConversationWindow::event(QEvent* event)
{
    switch (event->type()) {
        case QEvent::ScreenChangeInternal:
        case QEvent::DevicePixelRatioChange:
            updateScreenDpi();
            break;
        case QEvent::Move:
            // Every move is checked, but only a real monitor change does any
            // work: the body of the window decides which screen owns it, so a
            // window straddling a border does not flip back and forth.
            updateScreenDpi();
            break;
        default:
            break;
    }
    return QWidget::event(event);
}

void AiConversationWindow::updateScreenDpi()
{
    QScreen* screen = QGuiApplication::screenAt(frameGeometry().center());
    if (screen == nullptr) {
        if (QWindow* handle = windowHandle()) {
            screen = handle->screen();
        }
    }
    if (screen == nullptr) {
        screen = QGuiApplication::primaryScreen();
    }
    if (screen == nullptr) {
        return;
    }
    const qreal dpr = screen->devicePixelRatio();
    if (qFuzzyCompare(dpr, m_lastDevicePixelRatio)) {
        return;
    }
    m_lastDevicePixelRatio = dpr;
    AiLog::info(QStringLiteral("screen dpi changed: %1 (screen %2)")
                  .arg(dpr, 0, 'f', 3)
                  .arg(screen->name()));
    // Qt follows the platform's suggested rectangle for the new monitor, and
    // those values are physical pixels: taken as logical they double the
    // window. Measured on this machine, a 420x658 window came out with a page
    // widget of 768x1074 - which is exactly (840-72)x(1316-242), the physical
    // box minus its margins. The size the user chose is the same logical size
    // on every monitor, so re-apply it and hold it briefly: the suggested rect
    // can arrive a message later.
    AiLog::info(QStringLiteral("dpi: size=%1x%2 user=%3x%4 max=%5")
                  .arg(width())
                  .arg(height())
                  .arg(m_userSize.width())
                  .arg(m_userSize.height())
                  .arg(m_maximized ? QStringLiteral("true")
                                   : QStringLiteral("false")));
    if (!m_maximized && !m_userSize.isEmpty()) {
        m_dpiGuard = true;
        // No immediate correction: at this instant Qt still reports the old
        // density, so the logical size in hand belongs to the other monitor.
        // Let the suggested rectangle land first, then settle the size once the
        // density has caught up.
        QTimer::singleShot(600, this, [this]() {
            m_dpiGuard = false;
            enforceUserSize();
        });
    }
    // A DPI change does not resize the widget, so the WebView2 surfaces would
    // otherwise keep the rasterisation scale of the monitor they were created
    // on: the page is drawn for the wrong density (blurry, or a page laid out
    // for a much larger screen). Every page gets the new scale, including the
    // browsing tabs, whose hosts are in their own list.
    const auto apply = [dpr](WebTab* tab) {
        if (tab != nullptr && tab->webView != nullptr) {
            tab->webView->applyDpiChange(dpr);
        }
    };
    for (auto it = m_webTabs.constBegin(); it != m_webTabs.constEnd(); ++it) {
        apply(it.value());
    }
    for (WebTab* tab : m_browserTabs) {
        apply(tab);
    }
}

void AiConversationWindow::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    // Undo the platform's suggested rectangle while a monitor change settles.
    // Using the same size again is a no-op, so this cannot recurse.
    if (m_fixingSize) {
        return;
    }
    if (!m_dpiGuard || m_maximized || m_userSize.isEmpty()) {
        return;
    }
    // Only the "the platform made the window bigger" direction is corrected.
    // While Qt's density is catching up the reported logical size can be
    // temporarily *smaller* (a 420x658 window on a 200% monitor reads as
    // 210x329 for a moment); resizing in that state would multiply the real
    // pixel size, which is the opposite of what this guard is for.
    const int slackW = qMax(24, m_userSize.width() / 8);
    const int slackH = qMax(24, m_userSize.height() / 8);
    if (width() <= m_userSize.width() + slackW &&
        height() <= m_userSize.height() + slackH) {
        return;
    }
    AiLog::info(QStringLiteral("resize during dpi change: %1x%2 -> %3x%4")
                  .arg(event->size().width())
                  .arg(event->size().height())
                  .arg(m_userSize.width())
                  .arg(m_userSize.height()));
    m_fixingSize = true;
    resize(m_userSize);
    m_fixingSize = false;
}

void AiConversationWindow::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
#ifdef Q_OS_WIN
    // Qt re-applies its own window style while showing a native window, which
    // can drop the bit again. Re-assert it here (idempotent, one Get/Set pair).
    enableTaskbarClickToggle();
#endif
    m_everShown = true;
    // The window may have been parked on one monitor and restored on another.
    updateScreenDpi();
    if (event->spontaneous()) {
        return; // e.g. re-shown by the window manager
    }
    AiLog::info(QStringLiteral("AiConversationWindow showEvent"));
    // Deferred by one event-loop turn: ShowWindow() is asynchronous, so at the
    // moment showEvent arrives the native window may not be mapped yet.
    QTimer::singleShot(0, this, [this]() {
        if (isVisible()) {
            restoreWebViewSurfaces();
        }
    });
}

void AiConversationWindow::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange && !m_parked) {
        const bool minimized = windowState().testFlag(Qt::WindowMinimized);
        if (!minimized && isVisible()) {
            AiLog::info(QStringLiteral(
              "AiConversationWindow restored from minimize"));
            QTimer::singleShot(0, this, [this]() {
                if (isVisible() && !m_parked) {
                    restoreWebViewSurfaces();
                }
            });
        }
    }
}

void AiConversationWindow::closeEvent(QCloseEvent* event)
{
    // Application is quitting: accept the close. Keeping the window alive here
    // (the normal "park" behaviour) cancels the shutdown, because Qt asks every
    // window to close while the event loop unwinds.
    if (m_quitRequested) {
        AiLog::info(QStringLiteral("AiConversationWindow: closing for shutdown"));
        event->accept();
        return;
    }
    // NEVER actually hide this window. Hiding the native host HWND freezes the
    // embedded WebView2 renderers for good: their CDP callbacks stop firing and
    // no amount of put_IsVisible(TRUE) / bringToFront / repaint brings a DOM
    // command back (measured 2026-11-08 - the "close the window, screenshot
    // again, blank page" bug). Parking off-screen keeps WS_VISIBLE intact, so
    // the pages stay alive; the taskbar entry is dropped so it still looks
    // closed to the user.
    saveGeometry(); // before parking: saveGeometry() is a no-op while parked
    dismiss();
    event->ignore();
}

void AiConversationWindow::setQuitRequested(bool requested)
{
    m_quitRequested = requested;
}

void AiConversationWindow::saveGeometry()
{
    // A parked window must not persist its offscreen position.
    if (m_parked) {
        return;
    }
    // A maximized window must not persist the screen-sized rect either, or the
    // next start opens full-screen. The only caller is closeEvent(), which
    // parks the window right afterwards, so dropping the maximize state here is
    // never painted.
    if (m_maximized) {
        m_maximized = false;
        if (m_restoreGeometry.isValid()) {
            setGeometry(m_restoreGeometry);
        }
        updateMaxButton();
    }
    QSettings settings(ConfigHandler().configFilePath(), QSettings::IniFormat);
    settings.setValue(QString::fromLatin1(kGeometryKey), QWidget::saveGeometry());
}

void AiConversationWindow::persistSize()
{
    // Neither of these is a size the user picked: a maximized window fills the
    // monitor, and a parked one is off the desktop.
    if (m_maximized || m_parked) {
        return;
    }
    m_userSize = size();
    QSettings settings(ConfigHandler().configFilePath(), QSettings::IniFormat);
    settings.setValue(QString::fromLatin1(kSizeKey), size());
}

QSize AiConversationWindow::storedSize() const
{
    QSettings settings(ConfigHandler().configFilePath(), QSettings::IniFormat);
    return settings.value(QString::fromLatin1(kSizeKey)).toSize();
}

void AiConversationWindow::enforceUserSize()
{
    if (m_maximized || m_userSize.isEmpty()) {
        return;
    }
    // Correct the "grown by the platform" direction only. A temporarily
    // smaller logical size is what Qt reports while its density catches up, and
    // resizing then would double the real pixel size.
    const int slackW = qMax(24, m_userSize.width() / 8);
    const int slackH = qMax(24, m_userSize.height() / 8);
    const bool tooBig = width() > m_userSize.width() + slackW ||
                        height() > m_userSize.height() + slackH;
    AiLog::info(QStringLiteral("enforce size %1x%2 (window %3x%4) %5")
                  .arg(m_userSize.width())
                  .arg(m_userSize.height())
                  .arg(width())
                  .arg(height())
                  .arg(tooBig ? QStringLiteral("-> resize") : QStringLiteral("ok")));
    if (tooBig) {
        resize(m_userSize);
    } else if (size() == m_userSize && !m_fixingSize) {
        // Logical size already right, yet the window can still be drawn at the
        // old density: while parked offscreen Qt treats the window as 1:1, and
        // after restoreFromOffscreen() the logical size matches again so no
        // resize happens and the platform never re-derives the physical size.
        // The page is then rendered for the new density into a surface sized for
        // the old one - which is exactly "close the window, capture again, the
        // proportions are wrong". A one-pixel round trip pushes the geometry
        // through the platform again.
        m_fixingSize = true;
        resize(m_userSize.width() + 1, m_userSize.height() + 1);
        resize(m_userSize);
        m_fixingSize = false;
        AiLog::info(QStringLiteral("enforce size: re-applied %1x%2")
                      .arg(m_userSize.width())
                      .arg(m_userSize.height()));
    }
    // Even when the top-level size looks right, a monitor change can leave the
    // layout holding stale geometry - the WebView2 pages are sized by their
    // QTabWidget, not by this window. Re-running the layout is what hands them
    // the box that belongs to this size.
    if (m_rootLayout != nullptr) {
        m_rootLayout->invalidate();
        m_rootLayout->activate();
    }
}

void AiConversationWindow::restoreGeometry()
{
    QSettings settings(ConfigHandler().configFilePath(), QSettings::IniFormat);
    const QByteArray geo =
      settings.value(QString::fromLatin1(kGeometryKey)).toByteArray();
    if (!geo.isEmpty()) {
        QWidget::restoreGeometry(geo);
    }
    // Only the size is a preference. A window saved on a bigger screen has to
    // stay usable on a smaller one, so it never exceeds 90% of the available
    // area - that keeps the same relative size across resolutions.
    QScreen* screen = QGuiApplication::primaryScreen();
    if (screen == nullptr) {
        return;
    }
    const QRect avail = screen->availableGeometry();
    if (width() > avail.width() || height() > avail.height()) {
        const qreal ratio = qMin(qreal(avail.width()) / width(),
                                 qreal(avail.height()) / height());
        resize(qMax(kMinWindowWidth, int(width() * ratio)),
               qMax(kMinWindowHeight, int(height() * ratio)));
    }
    // Whatever came out of the stored geometry is the size in use from now on;
    // record it so a lost/absent geometry entry still opens at this shape.
    persistSize();
}
