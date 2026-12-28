// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QList>
#include <QPixmap>
#include <QPoint>
#include <QWidget>

class QLineEdit;
class QToolButton;
class QLabel;
class QIcon;
class QTabBar;
class QTabWidget;
class QTimer;
class QCloseEvent;
class QPaintEvent;
class QVBoxLayout;
class WebView2Host;
class AiDeliveryBar;
namespace ai { struct Question; }

// Describes a web-chat provider (e.g. DeepSeek, Doubao). Each provider has its
// own tab, its own WebView2 host, and an isolated user data folder so login
// cookies are never shared.
struct WebProvider
{
    QString id;              // stable key, e.g. "deepseek", "doubao", "custom-..."
    QString name;            // tab label, e.g. "DeepSeek", "豆包"
    QString url;             // official chat page
    QString userDataFolder;  // isolated WebView2 profile directory
    bool custom{ false };    // user-added website (not a built-in provider)
};

// Always-on-top conversation window. One tab per web provider (DeepSeek,
// Doubao, ...): an embedded WebView2 where the user signs in and chats on the
// official page. AIShot never renders an answer itself - the page does.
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

    // Where the window should appear: next to the capture selection (global
    // coordinates). An empty rect means "open at the default spot". Only the
    // size is persisted across runs, so this decides the position every time.
    void setBesideAnchor(const QRect& rect);

    // User-facing "close" (the X button, or Escape during a capture). WebView2
    // must never be hidden, so this parks the window offscreen and drops its
    // taskbar entry instead - visually the same as closing, but the pages stay
    // alive. Returns false when it was already dismissed.
    bool dismiss();

    // True while the window is presented to the user. A window that is only
    // parked for a capture still counts as open; a dismissed one does not.
    bool isOpen() const;

    // The application is shutting down: the next closeEvent must really close
    // the window. Without this the closeEvent only parks it offscreen and
    // ignores the event, which makes the process refuse to exit when the tray
    // "Quit" action asks Qt to close its windows.
    void setQuitRequested(bool requested);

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

    // A capture is in progress. Flameshot sets this when the overlay opens and
    // clears it when the overlay is gone. While it is true the window joins the
    // top-most band even with the pin off: the full-screen capture overlay is
    // itself top-most, so a merely "raised" window would stay invisible behind
    // it. Clearing it restores the z-order the pin asks for.
    void setCaptureActive(bool active);
    bool isCaptureActive() const { return m_captureActive; }

    // Register a web provider (creates its tab). Safe to call repeatedly.
    // `leftmost` inserts the new tab in front of every existing tab (used for
    // a newly added default site): it only shifts indices, existing pages and
    // their WebView2 hosts are not touched.
    void registerWebProvider(const WebProvider& provider, bool leftmost = false);

    // Ids of every registered provider tab (built-in and custom).
    QStringList webProviderIds() const;
    bool hasWebProvider(const QString& providerId) const;
    // Removes a custom provider tab and its isolated profile. Built-in tabs
    // are never removable. Used when Settings deletes a custom AI website.
    void removeWebProvider(const QString& providerId);
    void updateWebProviderName(const QString& providerId, const QString& name);

    // Open `providerId`: create + navigate only on first use, otherwise just
    // reuse the existing page so its conversation history is preserved.
    void openWebProvider(const QString& providerId);

    // Force a full rebuild + navigate for `providerId`. ONLY for the user's
    // explicit Refresh click; never call this automatically, because it wipes
    // the page's conversation history.
    void reopenWebProvider(const QString& providerId);

    // Build every provider's page and start loading it while the window stays
    // parked offscreen, so the first "AI search" only has to bring the window
    // back instead of waiting for a WebView2 environment and a cold page. The
    // send target is loaded first. Idempotent: pages that already exist are
    // never touched. Honours General/preloadAiWeb.
    void preloadWebProviders();

    // Navigate the current web provider (used to re-send to a switched tab).
    void ensureWebProviderLoaded(const QString& providerId);

    // Inject a local file into the current web provider's file input (CDP).
    void injectWebFile(const QString& filePath);

    // Reload the current web provider's page.
    void reloadWeb();

    // The id of the leftmost web provider tab (the default send target).
    // Empty if none registered.
    QString defaultWebProviderId() const;

    // Make `providerId` the leftmost tab, i.e. the default send target. The
    // default provider is always the first tab; callers persist the choice in
    // General/defaultAiProvider (a user drag persists it too via tabMoved).
    void setDefaultWebProvider(const QString& providerId);

    // The id of the leftmost tab (the default send target).
    QString defaultTargetId() const;

    // Make `providerId` the active tab.
    void activateWebProvider(const QString& providerId);
    // True when the provider's WebView exists and has been navigated at least
    // once (i.e. reusing it won't trigger a fresh navigation).
    bool isProviderLoaded(const QString& providerId) const;

    // Inject a local file into a specific provider's file input (CDP).
    void clearDeliveries();
    void prepareDelivery(const QString& providerId, const ai::Question& question,
                         bool fileReady);
    void injectWebFileTo(const QString& providerId, const QString& filePath);

    // Diagnostic: save a renderer-side PNG of `providerId`'s page.
    void captureWebPageTo(const QString& providerId, const QString& filePath);

    // Open `url` in a new, closable browsing tab. Used by the address bar and
    // by the browse diagnostic; the tab is not a send target, so screenshots
    // never go there.
    void openBrowserTab(const QString& url);

    // URL of the page the user is looking at (empty for non-provider tabs).
    QString currentUrl() const;

    // Close the most recently opened browsing tab. Fixed provider tabs are
    // never touched (they have no close button either).
    void closeLastBrowserTab();

    // Diagnostic: render the Qt chrome (tab bar, address bar, buttons) to a
    // PNG. The embedded WebView2 is a native child, so it is NOT part of the
    // grab - pair this with captureWebPageTo() to check both halves.
    bool captureChromeTo(const QString& filePath);

    // Diagnostic: run `script` in the page the user is looking at. Used to
    // prove that a page-initiated window.open() becomes an in-app tab instead
    // of a system window.
    void runScriptForDiagnostic(const QString& script);

    // True when the native window really carries WS_EX_TOPMOST. Diagnostic
    // aid: the pin icon must never disagree with the actual z-order.
    bool isAlwaysOnTop() const;

    // True while the pin toggle is on (window floats above other apps).
    bool isPinned() const { return m_pinned; }

    // Frameless window resizing, driven by the border strips. The top strip
    // lies under the custom title bar, so the bar starts the drag on behalf of
    // the window instead of moving it (see TitleBar in the .cpp).
    enum ResizeEdge
    {
        ResizeNone = 0,
        ResizeLeft = 1,
        ResizeRight = 2,
        ResizeBottom = 4,
        ResizeTop = 8,
    };
    // Returns false when the window cannot be resized (maximized).
    bool beginResize(int edges, const QPoint& globalPos);
    void dragResizeTo(const QPoint& globalPos);
    void endResize();
    bool isResizing() const { return m_resizeEdges != ResizeNone; }

signals:
    // Forwarded from the current web provider's WebView2 host.
    void webNavigationCompleted(const QString& providerId, const QString& url);
    // Forwarded from the current web provider's WebView2 host (CDP result).
    void retryImageRequested(const QString& providerId);
    void webFileInjected(const QString& providerId, const QString& resultJson);
    // Emitted when the user switches to a different web provider tab while a
    // screenshot is pending; the app should re-send it to `providerId`.
    void webProviderSwitched(const QString& providerId);
    // Emitted when the pin toggle changes. Turning it ON also means "I am done
    // selecting": the capture overlay must go away while this window stays.
    void pinToggled(bool pinned);

private slots:
    void togglePin(bool pinned);
    void onTabChanged(int index);
    void closeTabAt(int index);
    void refreshSpinner();

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;
    // Holds the window at the size the user chose while a monitor change is
    // being absorbed: the platform's suggested rectangle for the new monitor is
    // expressed in physical pixels and Qt applies it as a logical size, which
    // doubles the window. See updateScreenDpi().
    void resizeEvent(QResizeEvent* event) override;
    // Per-monitor DPI: a drag onto a monitor with another scaling factor does
    // not resize the widget, so nothing else would tell the embedded WebView2
    // surfaces to re-rasterise. Handled here (ScreenChangeInternal /
    // DevicePixelRatioChange) and on every move, decided by the window body.
    bool event(QEvent* event) override;
    // Rounded card + 1 px border + soft shadow. Everything outside the rounded
    // rectangle stays transparent (WA_TranslucentBackground).
    void paintEvent(QPaintEvent* event) override;

    // Frameless window: the strips along every edge resize it, the way the
    // border of a normal window would. The top strip lives under the custom
    // title bar, which hands its first pixels back to the border (TitleBar in
    // the .cpp) and moves the window everywhere else.
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    struct WebTab
    {
        QWidget* widget = nullptr;
        WebView2Host* webView = nullptr;
        AiDeliveryBar* delivery = nullptr;
        WebProvider provider;
        QLineEdit* address = nullptr; // rounded address bar of this page
        QPixmap favicon;              // supplied by the page, may stay empty
        bool loaded = false;          // page has been navigated at least once
        bool isExtra = false;         // user-opened browsing tab (closable)
        bool loading = false;         // navigation in flight -> tab spinner
    };

    void saveGeometry();
    void restoreGeometry();
    // Remembers the size the user last settled on, so the next start opens with
    // that shape instead of a hard-coded default. Called when a border drag
    // ends - waiting for closeEvent() was not enough: the window is normally
    // parked, not closed, and a process that exits from the tray never saves.
    void persistSize();
    QSize storedSize() const;
    // Brings the window (and therefore its WebView2 pages) back to the size the
    // user chose. Called whenever the window may have been resized by the
    // platform rather than by the user.
    void enforceUserSize();
    // Re-rasterise every WebView2 surface when the monitor that owns this
    // window changes density. Ownership is decided by the window body, so a
    // window straddling a monitor border does not flip back and forth.
    void updateScreenDpi();

    // Which border strips the cursor is on (bitwise combination of the values
    // of ResizeEdge), plus the drag that turns them into a real resize.
    int resizeEdgesAt(const QPoint& pos) const;
    void applyResizeCursor(int edges);
    // Maximized windows have no shadow/rounding, so the card margin collapses.
    void updateCardMargins();
    // Give the page the user is looking at the NORMAL memory target and push
    // every other page to LOW (ICoreWebView2_19). Never touches visibility, so
    // it cannot trigger the white-screen failure mode. Kill switch:
    // General/trimInactiveWebMemory=false.
    void applyMemoryTargets();
    // Custom title bar (the window is frameless): [title] ... [pin][min][close].
    // The pin button sits immediately left of the minimize button and uses the
    // same pin artwork as the capture toolbar.
    QWidget* buildTitleBar();
    void updatePinButton();
    void updateMaxButton();
    // Frameless windows have no system maximize box, and ShowWindow(SW_MAXIMIZE)
    // on one that lacks WS_THICKFRAME covers the taskbar. Maximize is therefore
    // "grow to the current screen's available geometry" plus a saved rect to
    // come back to.
    void toggleMaximize();
    // Changes the z-order in place. MUST NOT go through setWindowFlag(): Qt
    // destroys and re-creates the native window, which is what made the window
    // vanish and never come back on the next screenshot.
    void applyOnTop(bool onTop);
    // Frameless windows lose WS_MINIMIZEBOX, and Explorer only minimizes a
    // window whose taskbar button is clicked when that style bit is set.
    // Add it back (there is still no caption, so nothing of a title bar shows):
    // click the taskbar button once to minimize, again to restore.
    void enableTaskbarClickToggle();
    WebTab* webTabForProvider(const QString& providerId);
    WebTab* webTabForWidget(const QWidget* widget) const;
    WebTab* currentWebTab();
    QString webProviderIdForWidget(const QWidget* widget) const;
    void rebuildWebView(WebTab* tab);
    void rebuildWebView(const QString& providerId);
    void attachWebViewSignals(WebTab* tab);
    WebTab* createBrowserTab(const QString& url, const QString& label);
    QWidget* buildWebToolbar(WebTab* tab);
    void navigateFromAddressBar(WebTab* tab);
    void reloadWebTab(WebTab* tab);
    void setAddressText(WebTab* tab, const QString& url, bool force = false);
    void updateTabIcon(WebTab* tab);
    void updateSpinnerTimer();
    QPixmap spinnerFrame(int frame) const;
    QIcon fallbackTabIcon(const WebTab* tab) const;
    void removeCloseButton(int index);
    QString browserProfileFolder(const QString& id) const;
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
    QTabBar* m_tabBar = nullptr;
    QWidget* m_titleBar = nullptr;
    QLabel* m_titleLabel = nullptr;
    QToolButton* m_pinButton;
    QToolButton* m_minButton = nullptr;
    QToolButton* m_maxButton = nullptr;
    QToolButton* m_closeButton = nullptr;
    QVBoxLayout* m_rootLayout = nullptr; // card margin depends on maximize
    int m_resizeEdges = ResizeNone;     // border strip being dragged right now
    QPoint m_resizeStartGlobal;         // cursor position when the drag started
    QRect m_resizeStartGeometry;        // window geometry at that moment
    bool m_pinned = false;
    bool m_maximized = false;
    // The size the user settled on, in logical pixels. Authoritative while a
    // monitor change is in flight: Qt's suggested rectangle for the new monitor
    // must not be mistaken for a size the user asked for.
    QSize m_userSize;
    // Set for a moment after a DPI change so resizeEvent() can undo the
    // platform's suggested rectangle without fighting a real border drag.
    bool m_dpiGuard = false;
    // Re-entrancy latch for that correction: if the window manager refuses the
    // requested size, the resize would otherwise fire again forever.
    bool m_fixingSize = false;
    // Diagnostic only (AISHOT_OPAQUE_FRAME): run the same window without the
    // layered frame, to measure what the rounded card costs in page
    // compositing. Never set in normal operation.
    bool m_opaqueFrame = false;
    QRect m_restoreGeometry;
    QMap<QString, WebTab*> m_webTabs; // providerId -> tab (send targets only)
    QList<WebTab*> m_browserTabs;     // user-opened tabs, closable, never sent to
    QTimer* m_spinnerTimer = nullptr;
    int m_spinnerFrame = 0;
    int m_browserSeq = 0;              // names browser profiles per session
    bool m_programmaticSwitch = false; // suppress webProviderSwitched during
                                       // programmatic setCurrentWidget
    bool m_parked = false;             // window is offscreen for a capture
    bool m_captureActive = false;      // a capture overlay is open somewhere
    quint64 m_parkGeneration = 0;      // increments on every park
    bool m_taskbarHidden = false;      // taskbar entry removed ("closed" state)
    bool m_dismissed = false;          // user closed it; stay offscreen
    bool m_quitRequested = false;      // app is exiting; allow a real close
    bool m_everShown = false;          // has been presented at least once
    QPoint m_savedPos;                 // position to restore after the capture
    QRect m_besideAnchor;              // capture selection to open next to
    // Density of the monitor that last owned the window, used to skip no-op
    // WebView2 re-rasterisation while the window stays on the same screen.
    qreal m_lastDevicePixelRatio = 0;
    // Moves the window next to `anchor` (right, else left, else below).
    // Takes the rectangle by value on purpose: the caller passes m_besideAnchor
    // and this function clears that member as its one-shot guard, which through
    // a const reference would erase the argument itself.
    void placeBeside(QRect anchor);
};
