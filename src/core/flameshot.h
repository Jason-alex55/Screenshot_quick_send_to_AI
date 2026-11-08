// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include "core/capturerequest.h"
#include "ai/captureaicoordinator.h"
#include "ai/aiconversationwindow.h"
#include "ai/aisettings.h"
#include "ai/historyrepository.h"
#include "ai/openaiadapter.h"
#include "ai/webprovideradapter.h"
#include "widgets/capture/capturewidget.h"

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QVersionNumber>
#include <QWindow>

class ConfigWindow;
class InfoWindow;
class CaptureLauncher;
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

    void info();

#ifdef ENABLE_IMGUR
    void history();
#endif

    void openSavePath();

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
    void initAi();
    void releaseAi();
    void handleAiSearch(const QImage& image);
    void saveScreenshot(const QImage& image);
    void cleanupStaleTempFiles();
    void sendToTarget(const QString& targetId);
    void sendImageToProvider(const QString& providerId);
    void injectImageIntoWebView(const QString& providerId, const QString& url);
    void handleTargetSwitched(const QString& targetId);

    // class members
    static Origin m_origin;
    bool m_haveExternalWidget;

    QPointer<CaptureWidget> m_captureWindow;
    // Incremented for every capture. destroyed() callbacks from replaced
    // captures compare against it and leave the chat window alone.
    quint64 m_captureToken = 0;
    // Set when the user leaves the capture with Escape: the chat window must
    // then be dismissed with it instead of being restored to the screen.
    bool m_captureCancelled = false;
    WebProviderAdapter* m_webProvider = nullptr;
    AiConversationWindow* m_aiConversationWindow = nullptr;
    HistoryRepository* m_historyRepository = nullptr;
    QString m_activeConversationId;
    bool m_webModeActive = false;
    QString m_pendingWebFilePath;
    QImage m_pendingWebImage;
    QSet<QString> m_sentProviders; // web providers already sent for current shot
    // All temp screenshots created in this run. Removed after injection (with
    // a grace period) and force-cleaned in the destructor so screenshots never
    // survive a short-lived process.
    QSet<QString> m_tempFiles;
    QPointer<InfoWindow> m_infoWindow;
    QPointer<CaptureLauncher> m_launcherWindow;
    QPointer<ConfigWindow> m_configWindow;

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
#endif
#if (defined(Q_OS_MACOS) && ENABLE_IMGUR)
    QHotkey* m_HotkeyScreenshotHistory;
#endif
};
