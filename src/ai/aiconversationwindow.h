// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "ai/provideradapter.h"

#include <QPoint>
#include <QWidget>

class QTextEdit;
class QLineEdit;
class QPushButton;
class QTabWidget;
class QCloseEvent;
class WebView2Host;

// Describes a web-chat provider (e.g. DeepSeek, Doubao). Each provider has its
// own tab, its own WebView2 host, and an isolated user data folder so login
// cookies are never shared.
struct WebProvider
{
    QString id;              // stable key, e.g. "deepseek", "doubao"
    QString name;            // tab label, e.g. "DeepSeek", "豆包"
    QString url;             // official chat page
    QString userDataFolder;  // isolated WebView2 profile directory
};

// Always-on-top conversation window. Tabs:
//   - "AI Chat": native streaming answers for the API transport.
//   - one tab per web provider (DeepSeek, Doubao, ...): an embedded WebView2
//     where the user signs in and chats on the official page.
//
// The tab bar is a plain QTabWidget and its layout is left exactly as it was
// before the white-screen experiments. Capture-time handling (parkOffscreen)
// only moves the window; it never changes the widget hierarchy, tab order or
// visual appearance.
//
// IMPORTANT (white-screen root cause, measured 2026-11-08): hiding this window
// permanently kills the embedded WebView2 renderers - CDP then never answers
// again, and neither put_IsVisible(TRUE) nor a reload of the surface brings
// the page back. Closing the window therefore parks it offscreen and drops its
// taskbar button instead of calling hide()/close().
//
// READ FIRST: src/ai/docs/INVARIANTS.md before touching closeEvent, showEvent,
// showForRequest, parkOffscreen/restoreFromOffscreen or the tab handling.
class AiConversationWindow : public QWidget
{
    Q_OBJECT

public:
    explicit AiConversationWindow(QWidget* parent = nullptr);

    // Show/focus the window (also undoes a capture-time park).
    void showForRequest();

    // User-facing "close" (the X button, or Escape during a capture). WebView2
    // must never be hidden, so this parks the window offscreen and drops its
    // taskbar entry instead - visually the same as closing, but the pages stay
    // alive. Returns false when it was already dismissed.
    bool dismiss();

    // True while the window is presented to the user. A window that is only
    // parked for a capture still counts as open; a dismissed one does not.
    bool isOpen() const;

    // During a capture the window must not appear in the grabbed desktop, but
    // hiding it would kill all WebView2 renderers. Move it, still fully
    // visible, completely outside the virtual desktop instead. No WS_VISIBLE
    // change, no hideEvent, no IsVisible transition.
    void parkOffscreen();
    // `generation` binds a restore to a specific capture. A stale destroyed()
    // callback from the previous capture must not undo a newer park. Pass 0
    // (the default) to restore unconditionally, e.g. from showForRequest().
    // Returns true when the window was actually parked and has been moved back.
    bool restoreFromOffscreen(quint64 generation = 0);
    quint64 parkGeneration() const { return m_parkGeneration; }
    bool isParked() const { return m_parked; }

    // Clear the visible transcript for a brand-new conversation.
    void clearConversation();

    // Register a web provider (creates its tab). Safe to call repeatedly.
    void registerWebProvider(const WebProvider& provider);

    // Open `providerId`: create + navigate only on first use, otherwise just
    // reuse the existing page so its conversation history is preserved.
    void openWebProvider(const QString& providerId);

    // Force a full rebuild + navigate for `providerId`. ONLY for the user's
    // explicit Refresh click; never call this automatically, because it wipes
    // the page's conversation history.
    void reopenWebProvider(const QString& providerId);

    // Navigate the current web provider (used to re-send to a switched tab).
    void ensureWebProviderLoaded(const QString& providerId);

    // Inject a local file into the current web provider's file input (CDP).
    void injectWebFile(const QString& filePath);

    // Reload the current web provider's page.
    void reloadWeb();

    // The id of the leftmost web provider tab (the default send target).
    // Empty if none registered.
    QString defaultWebProviderId() const;

    // The id of the leftmost tab (the default send target). Returns "chat"
    // for the AI Chat tab, otherwise the web provider id.
    QString defaultTargetId() const;

    // True when the leftmost tab is the "AI Chat" tab (i.e. the default send
    // target is the API transport, not a web provider).
    bool isDefaultTargetChat() const;

    // Make `providerId` the active tab.
    void activateWebProvider(const QString& providerId);

    // Move the "AI Chat" tab to the last position (web providers first).
    void moveChatTabToEnd();

    // True when the provider's WebView exists and has been navigated at least
    // once (i.e. reusing it won't trigger a fresh navigation).
    bool isProviderLoaded(const QString& providerId) const;

    // Inject a local file into a specific provider's file input (CDP).
    void injectWebFileTo(const QString& providerId, const QString& filePath);

    // Diagnostic: save a renderer-side PNG of `providerId`'s page.
    void captureWebPageTo(const QString& providerId, const QString& filePath);

public slots:
    void onProviderEvent(const ChatEvent& event);

signals:
    // Emitted when the user wants to ask a follow-up text question.
    void followUpRequested(const QString& text);
    // Forwarded from the current web provider's WebView2 host.
    void webNavigationCompleted(const QString& providerId, const QString& url);
    // Forwarded from the current web provider's WebView2 host (CDP result).
    void webFileInjected(const QString& providerId, const QString& resultJson);
    // Emitted when the user switches to a different web provider tab while a
    // screenshot is pending; the app should re-send it to `providerId`.
    void webProviderSwitched(const QString& providerId);

private slots:
    void toggleAlwaysOnTop();
    void sendMessage();
    void reloadWebClicked();
    void onTabChanged(int index);

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    struct WebTab
    {
        QWidget* widget = nullptr;
        WebView2Host* webView = nullptr;
        WebProvider provider;
        bool loaded = false; // page has been navigated at least once
    };

    void appendAssistantText(const QString& text);
    void saveGeometry();
    void restoreGeometry();
    WebTab* webTabForProvider(const QString& providerId);
    WebTab* currentWebTab();
    QString webProviderIdForWidget(const QWidget* widget) const;
    void rebuildWebView(const QString& providerId);
    void switchToProvider(const QString& providerId);
    void notifyWebViewsHostMoved();
    void restoreWebViewSurfaces();
    void setTaskbarEntryVisible(bool visible);
    // Parked windows stay WS_VISIBLE, so Windows never moves keyboard focus
    // away from them the way hide() would. Hand foreground activation back or
    // this window swallows every key - including Escape in the capture window.
    void releaseForegroundActivation();
    QString currentProviderId() const;
    int tabIndexForProvider(const QString& providerId) const;

    QTabWidget* m_tabs;
    QWidget* m_chatTab;
    QTextEdit* m_transcript;
    QLineEdit* m_input;
    QPushButton* m_sendButton;
    QPushButton* m_pinButton;
    QMap<QString, WebTab*> m_webTabs; // providerId -> tab
    QString m_currentAssistantText;
    int m_assistantBlockStart = -1;
    bool m_programmaticSwitch = false; // suppress webProviderSwitched during
                                       // programmatic setCurrentWidget
    bool m_chatTabVisible = false;     // AI Chat tab is registered in m_tabs
    bool m_parked = false;             // window is offscreen for a capture
    quint64 m_parkGeneration = 0;      // increments on every park
    bool m_taskbarHidden = false;      // taskbar entry removed ("closed" state)
    bool m_dismissed = false;          // user closed it; stay offscreen
    bool m_everShown = false;          // has been presented at least once
    QPoint m_savedPos;                 // position to restore after the capture
};
