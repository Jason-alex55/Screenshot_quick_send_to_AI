// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "aiconversationwindow.h"

#include "ai/ailogging.h"
#include "ai/aisettings.h"
#include "ai/webview2host.h"

#ifdef Q_OS_WIN
#define NOMINMAX
#include <shobjidl.h>
#include <windows.h>
#endif

#include <QCloseEvent>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMap>
#include <QPushButton>
#include <QRect>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTextEdit>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>

namespace {
constexpr auto kGeometryKey = "conversationWindow/geometry";
constexpr auto kChatTabId = "chat";
} // namespace

AiConversationWindow::AiConversationWindow(QWidget* parent)
  : QWidget(parent)
{
    setWindowTitle(tr("AIShot AI Chat"));
    setWindowFlags(windowFlags() | Qt::WindowStaysOnTopHint);
    resize(420, 520);

    m_tabs = new QTabWidget(this);
    m_tabs->setMovable(true);

    // --- Chat tab ---
    m_chatTab = new QWidget();
    m_transcript = new QTextEdit(m_chatTab);
    m_transcript->setReadOnly(true);

    m_input = new QLineEdit(m_chatTab);
    m_input->setPlaceholderText(
      tr("Ask a follow-up question about the screenshot..."));

    m_sendButton = new QPushButton(tr("Send"), m_chatTab);

    auto* inputRow = new QHBoxLayout();
    inputRow->addWidget(m_input, 1);
    inputRow->addWidget(m_sendButton);

    auto* chatLayout = new QVBoxLayout(m_chatTab);
    chatLayout->addWidget(m_transcript, 1);
    chatLayout->addLayout(inputRow);

    // The "AI Chat" (API) tab is shown only when enabled in settings.
    m_chatTabVisible = AiSettings::instance().aiChatEnabled();
    if (m_chatTabVisible) {
        m_tabs->addTab(m_chatTab, tr("AI Chat"));
    }

    m_pinButton = new QPushButton(tr("Pin"), this);
    m_pinButton->setCheckable(true);
    m_pinButton->setChecked(true);

    auto* header = new QHBoxLayout();
    header->addStretch(1);
    header->addWidget(m_pinButton);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(header);
    layout->addWidget(m_tabs, 1);

    connect(m_sendButton, &QPushButton::clicked, this,
            &AiConversationWindow::sendMessage);
    connect(m_input, &QLineEdit::returnPressed, this,
            &AiConversationWindow::sendMessage);
    connect(m_pinButton, &QPushButton::toggled, this,
            &AiConversationWindow::toggleAlwaysOnTop);
    connect(m_tabs, &QTabWidget::currentChanged, this,
            &AiConversationWindow::onTabChanged);

    restoreGeometry();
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
    // screen position and comes back blank.
    for (auto it = m_webTabs.constBegin(); it != m_webTabs.constEnd(); ++it) {
        WebTab* tab = it.value();
        if (tab && tab->webView) {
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
    return true;
}

void AiConversationWindow::registerWebProvider(const WebProvider& provider)
{
    if (m_webTabs.contains(provider.id)) {
        return;
    }
    auto* tab = new WebTab;
    tab->provider = provider;
    tab->widget = new QWidget();

    auto* webLayout = new QVBoxLayout(tab->widget);
    webLayout->setContentsMargins(4, 4, 4, 4);

    // Local pointer: it is owned by the page and must not be stored in a
    // single member that every provider would overwrite.
    auto* reloadButton = new QPushButton(tr("Refresh"), tab->widget);
    auto* webToolbar = new QHBoxLayout();
    webToolbar->addStretch(1);
    webToolbar->addWidget(reloadButton);
    webLayout->addLayout(webToolbar);

    connect(reloadButton, &QPushButton::clicked, this,
            &AiConversationWindow::reloadWebClicked);

    // addTab() may emit currentChanged; suppress it so registration does not
    // look like a user tab switch (which would re-send a screenshot).
    m_programmaticSwitch = true;
    m_tabs->addTab(tab->widget, provider.name);
    m_programmaticSwitch = false;

    m_webTabs.insert(provider.id, tab);
}

void AiConversationWindow::rebuildWebView(const QString& providerId)
{
    WebTab* tab = webTabForProvider(providerId);
    if (!tab) {
        return;
    }
    AiLog::info(QStringLiteral("rebuildWebView: %1").arg(providerId));
    if (tab->webView) {
        tab->widget->layout()->removeWidget(tab->webView);
        delete tab->webView; // synchronous: release the user data folder
        tab->webView = nullptr;
    }

    tab->webView = new WebView2Host(tab->provider.userDataFolder, tab->widget);
    static_cast<QVBoxLayout*>(tab->widget->layout())->addWidget(tab->webView, 1);

    connect(tab->webView, &WebView2Host::navigationCompleted, this,
            [this, providerId](const QString& url) {
                emit webNavigationCompleted(providerId, url);
            });
    connect(tab->webView, &WebView2Host::fileInjected, this,
            [this, providerId](const QString& resultJson) {
                emit webFileInjected(providerId, resultJson);
            });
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
        rebuildWebView(providerId);
        tab->webView->navigate(tab->provider.url);
        tab->loaded = true;
    }
    switchToProvider(providerId);
    showForRequest();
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
    tab->loaded = true;
    tab->webView->navigate(tab->provider.url);
    switchToProvider(providerId);
    showForRequest();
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
}

void AiConversationWindow::injectWebFile(const QString& filePath)
{
    WebTab* tab = currentWebTab();
    if (tab && tab->webView) {
        tab->webView->injectFile(filePath);
    }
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
        tab->webView->injectFile(filePath);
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

void AiConversationWindow::reloadWebClicked()
{
    reloadWeb();
}

QString AiConversationWindow::webProviderIdForWidget(
  const QWidget* widget) const
{
    if (m_chatTabVisible && widget == m_chatTab) {
        return QString::fromLatin1(kChatTabId);
    }
    for (auto it = m_webTabs.constBegin(); it != m_webTabs.constEnd(); ++it) {
        if (it.value()->widget == widget) {
            return it.key();
        }
    }
    return QString();
}

QString AiConversationWindow::defaultWebProviderId() const
{
    // The leftmost web-provider tab is the default send target. The user can
    // reorder tabs, so look at the current order rather than a fixed index.
    for (int i = 0; i < m_tabs->count(); ++i) {
        const QString id = webProviderIdForWidget(m_tabs->widget(i));
        if (!id.isEmpty() && id != QString::fromLatin1(kChatTabId)) {
            return id;
        }
    }
    return QString();
}

QString AiConversationWindow::defaultTargetId() const
{
    if (m_tabs->count() == 0) {
        return QString();
    }
    return webProviderIdForWidget(m_tabs->widget(0));
}

bool AiConversationWindow::isDefaultTargetChat() const
{
    return m_chatTabVisible && m_tabs->count() > 0 &&
           m_tabs->widget(0) == m_chatTab;
}

void AiConversationWindow::activateWebProvider(const QString& providerId)
{
    switchToProvider(providerId);
}

void AiConversationWindow::moveChatTabToEnd()
{
    const int idx = tabIndexForProvider(QString::fromLatin1(kChatTabId));
    if (idx < 0 || idx == m_tabs->count() - 1) {
        return;
    }
    // QTabWidget::tabBar() is protected, so move the page through the public
    // removeTab()/insertTab() API. removeTab() does not delete the widget.
    const QString label = m_tabs->tabText(idx);
    QWidget* page = m_tabs->widget(idx);
    m_programmaticSwitch = true;
    m_tabs->removeTab(idx);
    m_tabs->insertTab(m_tabs->count(), page, label);
    m_programmaticSwitch = false;
}

AiConversationWindow::WebTab*
AiConversationWindow::webTabForProvider(const QString& providerId)
{
    return m_webTabs.value(providerId, nullptr);
}

AiConversationWindow::WebTab* AiConversationWindow::currentWebTab()
{
    const QString id = currentProviderId();
    return id.isEmpty() ? nullptr : webTabForProvider(id);
}

QString AiConversationWindow::currentProviderId() const
{
    const QString id = webProviderIdForWidget(m_tabs->currentWidget());
    return id == QString::fromLatin1(kChatTabId) ? QString() : id;
}

int AiConversationWindow::tabIndexForProvider(const QString& providerId) const
{
    if (providerId == QString::fromLatin1(kChatTabId)) {
        return m_chatTabVisible ? m_tabs->indexOf(m_chatTab) : -1;
    }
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
    const QString id = webProviderIdForWidget(m_tabs->widget(index));
    if (!id.isEmpty()) {
        emit webProviderSwitched(id);
    }
}

void AiConversationWindow::showForRequest()
{
    // Any explicit request re-opens a dismissed window: the user asked for it.
    m_dismissed = false;
    setTaskbarEntryVisible(true);
    const bool cameBackFromPark = restoreFromOffscreen();
    show();
    raise();
    activateWindow();
    if (cameBackFromPark) {
        // The window was off the desktop for a while; re-arm position, bounds
        // and foreground-tab state before the caller sends a screenshot.
        restoreWebViewSurfaces();
    }
    // Deliberately NO reload/navigate: the page and its conversation history
    // must survive across screenshots.
}

void AiConversationWindow::clearConversation()
{
    m_transcript->clear();
    m_currentAssistantText.clear();
    m_assistantBlockStart = -1;
}

void AiConversationWindow::onProviderEvent(const ChatEvent& event)
{
    switch (event.type) {
        case ChatEventType::Started:
            showForRequest();
            m_currentAssistantText.clear();
            m_transcript->moveCursor(QTextCursor::End);
            m_transcript->insertPlainText(QStringLiteral("\n"));
            m_assistantBlockStart = m_transcript->textCursor().position();
            break;
        case ChatEventType::Delta:
            m_currentAssistantText += event.text;
            appendAssistantText(m_currentAssistantText);
            break;
        case ChatEventType::Completed:
            m_assistantBlockStart = -1;
            break;
        case ChatEventType::Failed:
            m_assistantBlockStart = -1;
            m_transcript->moveCursor(QTextCursor::End);
            m_transcript->insertPlainText(
              tr("\n[Error] %1\n").arg(event.error));
            break;
        case ChatEventType::Cancelled:
            m_assistantBlockStart = -1;
            m_transcript->moveCursor(QTextCursor::End);
            m_transcript->insertPlainText(tr("\n[Cancelled]\n"));
            break;
    }
}

void AiConversationWindow::toggleAlwaysOnTop()
{
    const bool onTop = m_pinButton->isChecked();
    setWindowFlag(Qt::WindowStaysOnTopHint, onTop);
    show();
}

void AiConversationWindow::sendMessage()
{
    const QString text = m_input->text().trimmed();
    if (text.isEmpty()) {
        return;
    }
    m_input->clear();
    emit followUpRequested(text);
}

void AiConversationWindow::appendAssistantText(const QString& text)
{
    if (m_assistantBlockStart < 0) {
        m_assistantBlockStart = m_transcript->document()->characterCount() - 1;
    }
    QTextCursor cursor(m_transcript->document());
    cursor.setPosition(m_assistantBlockStart);
    cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
    cursor.insertText(text);
    m_transcript->moveCursor(QTextCursor::End);
    m_transcript->ensureCursorVisible();
}

void AiConversationWindow::restoreWebViewSurfaces()
{
    for (auto it = m_webTabs.constBegin(); it != m_webTabs.constEnd(); ++it) {
        WebTab* tab = it.value();
        if (tab && tab->webView) {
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

void AiConversationWindow::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    m_everShown = true;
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

void AiConversationWindow::saveGeometry()
{
    // A parked window must not persist its offscreen position.
    if (m_parked) {
        return;
    }
    QSettings settings(QSettings::IniFormat,
                       QSettings::UserScope,
                       QStringLiteral("AIShot"),
                       QStringLiteral("AIShot"));
    settings.setValue(QString::fromLatin1(kGeometryKey), QWidget::saveGeometry());
}

void AiConversationWindow::restoreGeometry()
{
    QSettings settings(QSettings::IniFormat,
                       QSettings::UserScope,
                       QStringLiteral("AIShot"),
                       QStringLiteral("AIShot"));
    const QByteArray geo =
      settings.value(QString::fromLatin1(kGeometryKey)).toByteArray();
    if (!geo.isEmpty()) {
        QWidget::restoreGeometry(geo);
    }
}
