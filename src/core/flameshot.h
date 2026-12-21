// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include "core/capturerequest.h"
#include "ai/aiconversationwindow.h"
#include "ai/aisession.h"
#include "config/configwindow.h"
#include "rope/ropewindow.h"
#include "widgets/capture/capturewidget.h"

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QVersionNumber>
#include <QWindow>
#include <memory>
#include <optional>

class InfoWindow;
class CaptureLauncher;
class WelcomeWizard;
class QWidget;
#ifdef ENABLE_IMGUR
class UploadHistory;
#endif
#if (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
class QHotkey;
#endif

enum ErrCode : uint8_t
{
    E_OK = 0,
    E_GENERAL,
    E_ABORTED,
    E_DBUSCONN,
    E_SIG_BASE = 128,
    E_SIGINT = E_SIG_BASE + 2,
    E_SIGTERM = E_SIG_BASE + 15,
};

class Flameshot : public QObject
{
    Q_OBJECT

public:
    enum Origin
    {
        CLI,
        DAEMON
    };

    static Flameshot* instance();
    ~Flameshot() override;

public slots:
    CaptureWidget* gui(
      const CaptureRequest& req = CaptureRequest::GRAPHICAL_MODE);
    void screen(CaptureRequest req, int const screenNumber = -1);
    void full(const CaptureRequest& req);
    void launcher();
    void config();
    // Open (or raise) the settings window on `page`.
    void openSettings(ConfigWindow::Page page);

    void info();

#ifdef ENABLE_IMGUR
    void history();
#endif

    void openSavePath();

    // First-run onboarding. shouldShowWelcome() is true until the wizard has
    // been completed or skipped once; showWelcomeWizard() is also reachable
    // from the tray menu at any time.
    bool shouldShowWelcome() const;
    void showWelcomeWizard();

    // Remember `providerId` as the default send target and present its page in
    // the AI window (used by the wizard and by the AI settings tab).
    void useWebProvider(const QString& providerId);

    // Apply edited custom-provider settings to the live AI window (add / drop
    // tabs) and make sure the configured default still exists.
    void reloadAiProviders();
    // Change the default screenshot target without opening/showing its page.
    void setDefaultAiProvider(const QString& providerId);

    // Call right before QCoreApplication::quit(). The AI window normally
    // refuses to close (it parks offscreen so WebView2 survives), and that
    // refusal also cancels the shutdown - the process then stays alive after
    // "Quit". This flips it into "really close" mode.
    void prepareForQuit();

    QVersionNumber getVersion();
    void refreshScreenshotHotkey();
    void openWebMode();

    // Unattended regression replay for the "second screenshot is blank" bug.
    // Only reachable via `--ai-web` + AISHOT_AI_SMOKE=1. Sends a generated
    // image, parks/restores the window and switches tabs like a real second
    // capture would, then sends again.
    void runWebSmokeTest();

    // Unattended check of the Escape contract (`--ai-web` +
    // AISHOT_ESC_DIAG=1). Builds a capture window WITHOUT showing it, so the
    // desktop is not disturbed, and drives deleteToolWidgetOrClose() once: a
    // single Escape must leave the capture regardless of any other state.
    void runEscDiagnostic();

    // Unattended check of the browser chrome (`--ai-web` +
    // AISHOT_BROWSE_DIAG=1): opens a Bing result tab the way the address bar
    // does, then saves a PNG of the Qt chrome (tab bar + address bar) next to
    // the renderer-side screenshots.
    void runBrowseDiagnostic();

    // Unattended check of the pin button in the AI window (`--ai-web` +
    // AISHOT_AIPIN_DIAG=1): toggles it off/on, proves the window never
    // disappears, that pinning closes an open capture, and that a later
    // park/showForRequest (the next screenshot) still brings it back.
    void runAiPinDiagnostic();

    // Unattended injection check (`--ai-web` + AISHOT_AI_INJECT_DIAG=1): sends
    // one generated screenshot to the default provider so the multi-method
    // image/prompt ladder can be exercised against a local test page.
    void runAiInjectDiagnostic();

    // Escape (cancelled capture) decision: with the pin on, only the capture
    // goes away and the conversation window returns; otherwise both go.
    void dismissOrKeepAiWindow(quint64 parkGeneration);

    // Diagnostic: put a real CaptureWidget behind m_captureWindow so the pin
    // path can be exercised without showing a full-screen overlay.
    void attachDiagnosticCapture();

public:
    static void setOrigin(Origin origin);
    static Origin origin();
    void setExternalWidget(bool b);
    bool haveExternalWidget();

signals:
    void captureTaken(QPixmap p);
    void captureFailed();

public slots:
    void requestCapture(const CaptureRequest& request);
    void exportCapture(const QPixmap& p,
                       QRect& selection,
                       const CaptureRequest& req);

private:
    Flameshot();
    bool resolveAnyConfigErrors();
    // Screenshot hotkey. applyScreenshotHotkey(force=true) rebuilds the
    // registration even when the configured shortcut did not change;
    // ensureScreenshotHotkey() is the post-capture safety net that re-registers
    // a hotkey the system dropped, so Alt+A keeps working on the Nth capture.
    void applyScreenshotHotkey(bool force);
    void ensureScreenshotHotkey(int attempt = 0);
    // Global hotkey that shows the AI web chat window (no screenshot).
    void applyOpenAiChatHotkey(bool force);
    // Creates / tears down the AI session. Both are thin wrappers around
    // AiSession so the lifetime hooks stay in one place in this file.
    void initAi();
    // Connects the rope overlay's action signals. Also applies the saved
    // on/off state so the strip is ready before the first capture.
    void initRope();
    // Opens a picture that hangs on the rope in the same pinned window the
    // capture uses, at its original size.
    void pinRopeShot(const QString& id);
    void releaseAi();

    // class members
    static Origin m_origin;
    bool m_haveExternalWidget;

    QPointer<CaptureWidget> m_captureWindow;
    // Request of the capture currently on screen. A cursor move to another
    // monitor restarts the capture with it (see
    // CaptureWidget::restartCaptureOnScreen). Optional because CaptureRequest
    // has no public default constructor.
    std::optional<CaptureRequest> m_activeCaptureRequest;
    // Incremented for every capture. destroyed() callbacks from replaced
    // captures compare against it and leave the chat window alone.
    quint64 m_captureToken = 0;
    // Set when the user leaves the capture with Escape: the chat window must
    // then be dismissed with it instead of being restored to the screen.
    bool m_captureCancelled = false;
    // Owns the window and the send pipeline. This class keeps a plain pointer
    // to the window because the capture flow, the tray menu and the
    // diagnostics all drive the widget directly.
    std::unique_ptr<AiSession> m_aiSession;
    AiConversationWindow* m_aiConversationWindow = nullptr;
    QPointer<InfoWindow> m_infoWindow;
    QPointer<CaptureLauncher> m_launcherWindow;
    QPointer<ConfigWindow> m_configWindow;
    QPointer<WelcomeWizard> m_welcomeWizard;

#if defined(Q_OS_MACOS)
public:
    void showDockIcon(QWidget* window);

private:
    void onWindowVisibilityChanged(QWindow::Visibility newVisibility);
    int m_dockIconVisibleCount = 0;
#endif

#if (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    QHotkey* m_HotkeyScreenshotCapture;
    // Text form of the shortcut currently registered (empty = none), used to
    // skip pointless unregister/register churn on every config file write.
    QString m_hotkeyShortcut;
    QHotkey* m_HotkeyOpenAiChat = nullptr;
    QString m_hotkeyOpenAiChat;
#endif
#if (defined(Q_OS_MACOS) && ENABLE_IMGUR)
    QHotkey* m_HotkeyScreenshotHistory;
#endif
};
