#include "trayicon.h"
#include "utils/uitheme.h"
#include "ai/ailogging.h"
#include "core/flameshot.h"
#include "core/flameshotdaemon.h"
#include "core/qguiappcurrentscreen.h"
#include "utils/confighandler.h"
#include "utils/globalvalues.h"
#include "utils/pathinfo.h"

#include <QApplication>
#include <QDateTime>
#include <QGuiApplication>
#include <QMessageBox>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QRegion>
#include <QScreen>
#include <QTimer>
#include <QUrl>

#if defined(Q_OS_MACOS)
#include <QOperatingSystemVersion>
#endif

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

#if defined(Q_OS_WIN)
// Both the tray menu and the shell's own tray flyout close when they lose the
// foreground. The menu must NOT take it while it is open (that would collapse
// the flyout too early); instead the click that dismisses the menu is handed
// to the window under the cursor, which is what makes the flyout close at the
// same moment, exactly like a native tray menu.
// A plain SetForegroundWindow() is often refused while another process owns
// the foreground, so the input queues are attached first.
bool forceForegroundWindow(HWND hwnd)
{
    if (hwnd == nullptr) {
        return false;
    }
    if (::GetForegroundWindow() == hwnd) {
        return true;
    }
    const HWND foreground = ::GetForegroundWindow();
    const DWORD foregroundThread =
      foreground != nullptr ? ::GetWindowThreadProcessId(foreground, nullptr) : 0;
    const DWORD thisThread = ::GetCurrentThreadId();
    if (foregroundThread != 0 && foregroundThread != thisThread) {
        ::AttachThreadInput(thisThread, foregroundThread, TRUE);
        const bool ok = ::SetForegroundWindow(hwnd) != FALSE;
        ::AttachThreadInput(thisThread, foregroundThread, FALSE);
        return ok;
    }
    return ::SetForegroundWindow(hwnd) != FALSE;
}

// Qt cannot see clicks that land on other applications, so the menu watches
// the low-level mouse stream while it is visible and closes on the first click
// outside its own rectangle.
HHOOK g_trayMenuHook = nullptr;
TrayIcon* g_trayMenuOwner = nullptr;

LRESULT CALLBACK trayMenuMouseProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION && g_trayMenuOwner != nullptr &&
        (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN ||
         wParam == WM_MBUTTONDOWN)) {
        TrayIcon* owner = g_trayMenuOwner;
        // Queued: hiding the menu from inside the hook re-enters the window
        // procedure while Windows is still dispatching the click.
        QMetaObject::invokeMethod(
          owner, [owner]() { owner->handleGlobalMouseDown(); },
          Qt::QueuedConnection);
    }
    return CallNextHookEx(g_trayMenuHook, code, wParam, lParam);
}
#endif

// Material icons ship as black/white SVGs, so the colour is applied here: the
// menu needs a muted red for Quit and neutral grey for everything else.
QIcon tintedIcon(const QString& file, const QColor& color)
{
    const QPixmap source =
      QIcon(file).pixmap(QSize(16, 16), QIcon::Normal, QIcon::Off);
    QPixmap tinted(source.size());
    tinted.setDevicePixelRatio(source.devicePixelRatio());
    tinted.fill(Qt::transparent);
    QPainter painter(&tinted);
    painter.drawPixmap(0, 0, source);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(tinted.rect(), color);
    painter.end();
    return QIcon(tinted);
}

} // namespace

TrayIcon::TrayIcon(QObject* parent)
  : QSystemTrayIcon(parent)
{
    initMenu();

    const auto updateTip = [this] {
        const auto shortcut = ConfigHandler().shortcut("TAKE_SCREENSHOT");
        setToolTip(shortcut.isEmpty() ? QStringLiteral("AIShot")
                                     : QStringLiteral("AIShot  ·  %1").arg(shortcut));
    };
    updateTip();
    connect(ConfigHandler::getInstance(), &ConfigHandler::fileChanged,
            this, updateTip);
#if defined(Q_OS_MACOS)
    // Because of the following issues on MacOS "Catalina":
    // https://bugreports.qt.io/browse/QTBUG-86393
    // https://developer.apple.com/forums/thread/126072
    auto currentMacOsVersion = QOperatingSystemVersion::current();
    if (currentMacOsVersion >= QOperatingSystemVersion::MacOSBigSur) {
        setContextMenu(m_menu);
    }
#else
    // Shown by hand instead of setContextMenu(): the menu is still a plain
    // popup window, but it has to be pushed to the foreground the way a native
    // tray menu is (see showMenu()).
#endif
    QIcon icon =
      QIcon::fromTheme("flameshot-tray", QIcon(GlobalValues::trayIconPath()));

#if defined(Q_OS_MACOS)
    if (currentMacOsVersion >= QOperatingSystemVersion::MacOSBigSur) {
        icon.setIsMask(true);
    }
#endif

#if defined(Q_OS_WIN)
    // Supply the actual tray sizes for 100%, 125%, 150% and 200% displays.
    const QPixmap original(GlobalValues::trayIconPath());
    if (!original.isNull()) {
        for (int side : { 16, 20, 24, 32 }) {
            icon.addPixmap(original.scaled(side, side, Qt::KeepAspectRatio,
                                           Qt::SmoothTransformation));
        }
    }
#endif
    setIcon(icon);

#if defined(Q_OS_MACOS)
    if (currentMacOsVersion < QOperatingSystemVersion::MacOSBigSur) {
        // Because of the following issues on MacOS "Catalina":
        // https://bugreports.qt.io/browse/QTBUG-86393
        // https://developer.apple.com/forums/thread/126072
        auto trayIconActivated = [this](QSystemTrayIcon::ActivationReason r) {
            if (m_menu->isVisible()) {
                m_menu->hide();
            } else {
                m_menu->popup(QCursor::pos());
            }
        };
        connect(this, &QSystemTrayIcon::activated, this, trayIconActivated);
    }
#else
    connect(this, &TrayIcon::activated, this, [this](ActivationReason r) {
        if (r == Trigger) {
            startGuiCapture();
        } else if (r == Context) {
            showMenu();
        }
    });
#endif

    // The mouse hook only has to exist while the menu is on screen.
    connect(m_menu, &QMenu::aboutToShow, this, &TrayIcon::installMenuHook);
    connect(m_menu, &QMenu::aboutToHide, this, &TrayIcon::removeMenuHook);

#ifdef Q_OS_WIN
    // Ensure proper removal of tray icon when program quits on Windows.
    connect(qApp, &QCoreApplication::aboutToQuit, this, &TrayIcon::hide);
#endif

    show(); // TODO needed?



    if (ConfigHandler().showStartupLaunchMessage()) {
        showMessage(
          "AIShot",
          QObject::tr(
            "Hello, I'm here! Click icon in the tray to take a screenshot or "
            "click with a right button to see more options."),
          icon,
          3000);
    }

}

TrayIcon::~TrayIcon()
{
    removeMenuHook();
    delete m_menu;
}

void TrayIcon::initMenu()
{
    m_menu = new QMenu();

    // No "take screenshot" entry: a left click on the tray icon already starts
    // a capture, and the launcher below it is the explicit way in. The delay
    // itself lives inside the launcher; hovering the entry explains that.
    m_launcherAction = new QAction(tr("Open Launcher"), this);
    connect(m_launcherAction,
            &QAction::triggered,
            Flameshot::instance(),
            &Flameshot::launcher);
    m_launcherAction->setToolTip(
      tr("延迟自动截图：打开后选好秒数，时间一到自动截取全屏并保存。"));

    auto* webChatAction = new QAction(tr("Open AI Web Chat"), this);
    connect(webChatAction,
            &QAction::triggered,
            Flameshot::instance(),
            &Flameshot::openWebMode);
    auto* configAction = new QAction(tr("Settings"), this);
    connect(configAction,
            &QAction::triggered,
            Flameshot::instance(),
            &Flameshot::config);

    QAction* quitAction = new QAction(tr("Quit"), this);
    connect(quitAction, &QAction::triggered, qApp, []() {
        AiLog::info(QStringLiteral("tray: quit requested"));
        // The AI window refuses to close (it parks offscreen so WebView2
        // survives); that refusal also swallowed the shutdown request.
        Flameshot::instance()->prepareForQuit();
        QCoreApplication::quit();
    });

    // Informational: this build has no update checker, so the entry simply
    // reports the version that is running.
    m_versionAction = new QAction(tr("Check for updates"), this);
    connect(m_versionAction, &QAction::triggered, this, []() {
        QMessageBox::information(nullptr,
                                 QStringLiteral("AIShot"),
                                 GlobalValues::versionInfo());
    });

#ifdef ENABLE_IMGUR
    // recent screenshots
    QAction* recentAction = new QAction(tr("Latest Uploads"), this);
    connect(recentAction,
            &QAction::triggered,
            Flameshot::instance(),
            &Flameshot::history);
#endif
    auto* openSavePathAction = new QAction(tr("Open Save Path"), this);
    connect(openSavePathAction,
            &QAction::triggered,
            Flameshot::instance(),
            &Flameshot::openSavePath);

    m_menu->setObjectName("trayMenu");
    auto refreshColors = [this, webChatAction, openSavePathAction, configAction, quitAction] {
        const auto& theme = UiTheme::instance();
        const auto dir = PathInfo::blackIconPath();
        m_launcherAction->setIcon(tintedIcon(dir + "apps.svg", theme.text));
        webChatAction->setIcon(tintedIcon(dir + "auto-awesome.svg", theme.accent));
        openSavePathAction->setIcon(tintedIcon(dir + "filepath.svg", theme.text));
        configAction->setIcon(tintedIcon(dir + "config.svg", theme.text));
        m_versionAction->setIcon(tintedIcon(dir + "redo-variant.svg", theme.muted));
        quitAction->setIcon(tintedIcon(dir + "exit-to-app.svg",
                                       theme.dark ? QColor("#FF8994") : QColor("#B02837")));
    };
    refreshColors();
    connect(&UiTheme::instance(), &UiTheme::changed, this, refreshColors);
    // Display the registered hotkey without registering a second shortcut.
    auto refreshShortcut = [webChatAction] {
        auto text = tr("Open AI Web Chat");
        const auto shortcut = ConfigHandler().shortcut("OPEN_AI_CHAT");
        if (!shortcut.isEmpty()) {
            text += QStringLiteral("\t") + shortcut;
        }
        webChatAction->setText(text);
    };
    refreshShortcut();
    connect(m_menu, &QMenu::aboutToShow, this, refreshShortcut);
    m_menu->setMinimumWidth(238);
    UiTheme::instance().bindMenu(m_menu);
    // Hovering "Open Launcher" explains the delay behaviour; QMenu hides
    // action tooltips unless this is switched on.
    m_menu->setToolTipsVisible(true);

    // Two rules, three groups: the things you do while working, the settings
    // pair, then Quit on its own.
    m_menu->addAction(m_launcherAction);
    m_menu->addAction(webChatAction);
#ifdef ENABLE_IMGUR
    m_menu->addAction(recentAction);
#endif
    m_menu->addAction(openSavePathAction);
    m_menu->addSeparator();
    m_menu->addAction(configAction);
    m_menu->addAction(m_versionAction);
    m_menu->addSeparator();
    m_menu->addAction(quitAction);
}

void TrayIcon::showMenu()
{
    // A click on the tray icon reaches the hook first (it hides the menu) and
    // the icon's Context signal a moment later; without this window the menu
    // would pop up again on the same click.
    if (QDateTime::currentMSecsSinceEpoch() - m_lastMenuHideMs < 300) {
        return;
    }
    // Deliberately no foreground grab here: the menu must stay passive so the
    // shell's tray flyout keeps its normal lifetime until the user clicks
    // somewhere else.
    m_menu->popup(QCursor::pos());
}

void TrayIcon::handleGlobalMouseDown()
{
    if (m_menu == nullptr || !m_menu->isVisible()) {
        return;
    }
    // QCursor::pos() rather than the hook's coordinates: Windows reports
    // physical pixels, Qt geometry is in logical ones.
    if (m_menu->frameGeometry().contains(QCursor::pos())) {
        return;
    }
    m_lastMenuHideMs = QDateTime::currentMSecsSinceEpoch();
    m_menu->hide();
#ifdef Q_OS_WIN
    // The menu swallowed the click (it owns the mouse capture), so the window
    // underneath never got activated. Handing it the foreground now is what
    // makes the shell's tray flyout collapse together with the menu - the same
    // result a native tray menu produces.
    POINT pt;
    if (::GetCursorPos(&pt) != FALSE) {
        const HWND menuHwnd = reinterpret_cast<HWND>(m_menu->winId());
        HWND target = ::GetAncestor(::WindowFromPoint(pt), GA_ROOT);
        if (target == nullptr || target == menuHwnd) {
            target = ::GetShellWindow();
        }
        if (!forceForegroundWindow(target)) {
            forceForegroundWindow(::GetShellWindow());
        }
    }
#endif
}

void TrayIcon::installMenuHook()
{
#if defined(Q_OS_WIN)
    if (g_trayMenuHook != nullptr) {
        return;
    }
    g_trayMenuOwner = this;
    g_trayMenuHook = ::SetWindowsHookExW(
      WH_MOUSE_LL, trayMenuMouseProc, ::GetModuleHandleW(nullptr), 0);
    if (g_trayMenuHook == nullptr) {
        g_trayMenuOwner = nullptr;
        AiLog::warn(QStringLiteral("tray: mouse hook could not be installed"));
    }
#endif
}

void TrayIcon::removeMenuHook()
{
#if defined(Q_OS_WIN)
    if (g_trayMenuHook != nullptr) {
        ::UnhookWindowsHookEx(g_trayMenuHook);
        g_trayMenuHook = nullptr;
    }
    g_trayMenuOwner = nullptr;
#endif
}

void TrayIcon::startGuiCapture()
{
    auto* widget = Flameshot::instance()->gui();
#if !defined(DISABLE_UPDATE_CHECKER)
    FlameshotDaemon::instance()->showUpdateNotificationIfAvailable(widget);
#endif
}

