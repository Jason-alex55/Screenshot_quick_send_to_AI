// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QElapsedTimer>
#include <QPixmap>
#include <QWidget>
#include <functional>
#include <memory>

#ifdef Q_OS_WIN

#include <unknwn.h>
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

    // Inject `filePath` into the page through the Chrome DevTools Protocol.
    // The trusted `DOM.setFileInputFiles` path is tried first. When `custom` is
    // true (user-added AI website) its retry window is shorter and a fallback
    // ladder follows if no usable input is found / accepted:
    //   JS file input -> synthetic paste/drop -> clipboard Ctrl+V ->
    //   upload-button click with intercepted file chooser.
    // Emits fileInjected() once with {"error":...} on failure or a result
    // object on success.
    void injectFile(const QString& filePath, bool custom = false);

    // Press the page's own Send button once the attached screenshot has
    // settled (no upload progress left, button enabled). Only the user-facing
    // "send automatically" option calls this; without it the image stays in
    // the composer exactly as before. Falls back to focusing the composer and
    // dispatching Enter when the page has no recognisable Send button.
    void autoSend();
    void cancelComposition();

    // Type `text` into the page's composer, i.e. the question that travels
    // with the screenshot. Tries Input.insertText first, then JS execCommand /
    // value setter / synthetic paste / clipboard Ctrl+V, verifying the text
    // actually landed. Emits promptInserted(ok) when finished.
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
    void navigationFailed();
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
    // Emitted after injectFile() completes, with the CDP result JSON (or a
    // {"method":"..."} description for a fallback method).
    void fileInjected(const QString& resultJson);
    // Emitted once after insertPrompt() finishes its attempt ladder: true when
    // the prompt text was verified in the page's editor.
    void promptInserted(bool ok);
    void autoSendFinished(bool triggered);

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
    // Runtime.evaluate with returnByValue, so a small probe script can report
    // back the state of the page (used by autoSend / injection).
    void evalJson(const QString& script,
                  const std::function<void(const QString&)>& done,
                  bool userGesture = false);
    void dispatchCtrlKey(char key, int virtualKey);
    // Real (isTrusted) left click at a viewport point. Sites ignore
    // element.click() from an injected script.
    void clickPoint(int x, int y);

    // --- Multi-method screenshot injection (see webview2host.md) ---
    void beginImageInjection(const QString& filePath, bool custom);
    void runImageStep(quint64 run);
    void advanceImageStep(quint64 run, const QString& reason);
    void finishImageSuccess(quint64 run,
                            const QString& method,
                            const QString& resultJson = QString());
    void finishImageFailure(quint64 run, const QString& reason);
    void startCdpInputLookup(quint64 run, int retriesLeft);
    void queryPickedInputNode(quint64 run, const QString& marker);
    void sendSetFileInputFiles(const QString& paramsJson,
                               quint64 run,
                               const QString& via);
    QString imageBase64() const;
    void enableFileChooserInterception(
      bool enabled,
      quint64 run,
      const std::function<void(bool)>& done = {});
    void handleFileChooserEvent();

    // --- Multi-method prompt insertion ---
    void focusEditorForPrompt(const QString& text, quint64 ticket, int nextAttempt);
    void runPromptAttempt(int attempt, const QString& text, quint64 ticket);
    void verifyPromptAttempt(int attempt, const QString& text, quint64 ticket);
    void finishPromptAttempt(const QString& text, bool ok, const QString& method);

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

    // Image-injection strategy ladder state. m_injectRun identifies the current
    // injectFile() call; every async callback checks it so an older ladder can
    // never emit or inject into a newer shot.
    quint64 m_injectRun = 0;
    int m_imageStep = 0;
    bool m_injectFinished = true;
    bool m_injectCustom = false;
    bool m_imageJsPicked = false;
    QString m_injectFilePath;
    QString m_imageMarker;
    // File-chooser interception used by the upload-button fallback.
    quint64 m_fileChooserRun = 0;
    bool m_waitingForFileChooser = false;
    bool m_chooserIntercepting = false;
    QString m_fileChooserEventJson;
    Microsoft::WRL::ComPtr<IUnknown> m_fileChooserReceiver;

    // Prompt insertion ladder state.
    quint64 m_promptTicket = 0;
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
    void injectFile(const QString&, bool = false) {}
    void autoSend() {}
    void cancelComposition() {}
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
    void navigationFailed();
    void sourceChanged(const QString& url);
    void faviconChanged(const QPixmap& icon);
    void newWindowRequested(const QString& url);
    void fileInjected(const QString& resultJson);
    void promptInserted(bool ok);
    void autoSendFinished(bool triggered);
};
#endif
