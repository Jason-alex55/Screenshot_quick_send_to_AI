// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QElapsedTimer>
#include <QPixmap>
#include <QWidget>
#include <functional>

#ifdef Q_OS_WIN

#include <wrl.h>

struct ICoreWebView2;
struct ICoreWebView2Controller;
struct ICoreWebView2Environment;

// Embeds a WebView2 control inside a Qt widget. The controller owns a native
// child HWND that is kept in sync with the widget's geometry and DPI.
//
// READ FIRST: src/ai/docs/INVARIANTS.md
// The embedded renderer dies permanently if its host window is ever hidden, and
// it drops CDP commands if it does not believe it is the foreground tab. Both
// were real, user-visible blank-screen bugs. This class therefore has no hide /
// suspend / resume entry point on purpose - only restoreSurface().
class WebView2Host : public QWidget
{
    Q_OBJECT

public:
    explicit WebView2Host(const QString& userDataFolder,
                          QWidget* parent = nullptr);
    ~WebView2Host() override;

    // Navigate the embedded view to `url`.
    void navigate(const QString& url);

    // Reload the current page (used to recover a blank/stale renderer).
    void reload();

    // Execute JavaScript in the page. No-op if the view is not ready.
    void executeScript(const QString& script);

    // Inject `filePath` into the page's file input via the Chrome DevTools
    // Protocol (DOM.setFileInputFiles). This is the reliable, officially
    // supported way to attach a local file to a web page, bypassing the
    // browser's restriction on programmatic file input values.
    // Returns immediately; the result is delivered via fileInjected().
    void injectFile(const QString& filePath);

    // Press the page's own Send button once the attached screenshot has
    // settled (no upload progress left, button enabled). Only the user-facing
    // "send automatically" option calls this; without it the image stays in
    // the composer exactly as before. Falls back to focusing the composer and
    // dispatching Enter when the page has no recognisable Send button.
    void autoSend();

    // Type `text` into the page's composer, i.e. the question that travels
    // with the screenshot. Uses Input.insertText so the site's own editor
    // (React textarea, Quill contenteditable) sees a normal insertion;
    // assigning .value from script is ignored by both.
    void insertPrompt(const QString& text);

    // Force Chromium to re-composite the page after the host window was
    // hidden and shown again (e.g. a QTabWidget tab switch). Called before
    // injecting a screenshot into a reused tab so the page is visibly alive.
    // Optional manual API: the normal flow no longer calls it.
    void forceRepaint();

    // Tell the page it is the foreground tab (CDP Page.bringToFront). This is
    // the browser-side "tab activated" step that WebView2 does not perform on
    // its own; without it a page that was covered by another tab stays in the
    // hidden lifecycle state and its renderer stops servicing CDP commands.
    // Does NOT navigate, reload or discard the DOM.
    void activatePage();

    // The window was dragged onto a monitor with another scaling factor (or
    // the scaling itself changed). WebView2 rasterises at the scale it was
    // told, and a pure DPI change does not resize the widget, so the control
    // has to be re-rasterised and its bounds recomputed in physical pixels.
    void applyDpiChange(qreal scale);

    // The top-level host window was moved without changing the control bounds
    // (e.g. parked offscreen for a screen capture). WebView2 must be told, or
    // its composition origin / occlusion bookkeeping points at the old place
    // and the surface stays blank after being moved back.
    void notifyHostMoved();

    // Re-arm the control after the *top-level* window came back from a
    // minimize or an offscreen park. Re-applies position, real bounds and
    // foreground-tab state so Chromium composite the page again.
    //
    // NOTE: there is deliberately no "hide" counterpart. Calling
    // ICoreWebView2Controller::put_IsVisible(FALSE) - and equally just hiding
    // the host HWND - permanently kills CDP responsiveness for that renderer
    // on this runtime (measured 2026-11-08). The host window is therefore
    // never hidden: closing the chat window parks it offscreen instead.
    void restoreSurface();

    // Ask Chromium to trim (LOW) or un-trim (NORMAL) this page's memory.
    // This is ICoreWebView2_19::put_MemoryUsageTargetLevel: a hint, not a
    // teardown - the DOM, the conversation and the renderer stay alive, and
    // unlike TrySuspend it does NOT require IsVisible to be false (which is
    // forbidden here, see the note above). Best effort by design: the page may
    // keep more than the target if it is busy.
    void setMemoryUsageTargetLevel(bool low);

    // Diagnostic: ask the renderer for a PNG of the current page and save it.
    // Only the renderer can produce this, so a saved non-blank file proves the
    // page is alive and painted (and not just "the window is on screen").
    void capturePageTo(const QString& filePath);

    // Current document URL as the browser sees it (empty until the first
    // navigation). Used to fill the address bar.
    QString currentUrl() const;

signals:
    // Emitted once the control is ready to accept navigation.
    void ready();
    // Emitted when a navigation starts; the tab shows its loading spinner
    // until the matching navigationCompleted/sourceChanged settles it.
    void navigationStarted(const QString& url);
    // Emitted when a page navigation completes.
    void navigationCompleted(const QString& url);
    // Emitted whenever the document URL changes, including in-page (SPA)
    // route changes that never trigger a full navigation. This is what keeps
    // the address bar in sync with DeepSeek/Doubao's client-side routing.
    void sourceChanged(const QString& url);
    // Emitted when the page's own favicon becomes available. Only fires when
    // the installed runtime exposes ICoreWebView2_15; callers must keep a
    // fallback icon for the case where it never arrives.
    void faviconChanged(const QPixmap& icon);
    // Emitted when the page asks for a new window (target="_blank" links,
    // window.open(), Ctrl+click). The request is always cancelled
    // (put_Handled(TRUE)) so WebView2 never hands it to the system browser;
    // the URL is delivered here so the app can show it in its own tab instead.
    // `url` is empty for about:blank popups that only exist to be scripted.
    void newWindowRequested(const QString& url);
    // Emitted after injectFile() completes, with the CDP result JSON.
    void fileInjected(const QString& resultJson);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void createController();
    void resizeController();
    // Keeps the rasterisation scale and the controller bounds derived from the
    // same number. See the definition for why they must not be taken from two
    // different sources.
    void syncRasterScale(qreal scale);
    bool isAllowedInjectionTarget() const;
    void setFileInputFiles(const QString& filePath,
                           const QString& nodeId);
    void findAndInject(const QString& filePath, int retriesLeft);
    // Runtime.evaluate with returnByValue, so a small probe script can report
    // back the state of the page (used by autoSend).
    void evalJson(const QString& script,
                  const std::function<void(const QString&)>& done);
    // Real (isTrusted) left click at a viewport point. Sites ignore
    // element.click() from an injected script.
    void clickPoint(int x, int y);

    QString m_userDataFolder;
    QString m_pendingUrl;
    QString m_expectedHost;        // host of the URL passed to navigate()
    bool m_repaintPending = false; // coalesce repeated forceRepaint() calls
    // Density the controller is currently configured for. Bounds are in
    // physical pixels and must be computed with exactly this value, never with
    // the widget's own devicePixelRatioF(): the two are updated at different
    // moments during a monitor change and mixing them makes the page render at
    // the wrong scale (the "AI window proportions look wrong, fixed by
    // resizing" bug). 0 means "not established yet".
    qreal m_rasterScale = 0.0;
    Microsoft::WRL::ComPtr<ICoreWebView2Environment> m_environment;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> m_controller;
    Microsoft::WRL::ComPtr<ICoreWebView2> m_webView;
    // Bumped on every injection attempt so a late CDP completion or watchdog
    // from a superseded attempt can be recognised and dropped.
    quint64 m_injectTicket = 0;
    // Timestamp of the last hide -> show of the top-level host window. A
    // freshly re-shown control needs a moment to allocate a new composition
    // surface; CDP DOM commands sent into that window are dropped.
    QElapsedTimer m_reshownAt;
    // Bumped by every autoSend() so a stale poll from a superseded shot stops.
    quint64 m_autoSendTicket = 0;
};

#else
class WebView2Host : public QWidget
{
    Q_OBJECT
public:
    explicit WebView2Host(const QString&, QWidget* parent = nullptr)
      : QWidget(parent)
    {}
    void navigate(const QString&) {}
    void reload() {}
    void executeScript(const QString&) {}
    void injectFile(const QString&) {}
    void autoSend() {}
    void insertPrompt(const QString&) {}
    void forceRepaint() {}
    void activatePage() {}
    void applyDpiChange(qreal) {}
    void notifyHostMoved() {}
    void restoreSurface() {}
    void capturePageTo(const QString&) {}
    QString currentUrl() const { return {}; }
signals:
    void ready();
    void navigationStarted(const QString& url);
    void navigationCompleted(const QString& url);
    void sourceChanged(const QString& url);
    void faviconChanged(const QPixmap& icon);
    void newWindowRequested(const QString& url);
    void fileInjected(const QString& resultJson);
};
#endif
