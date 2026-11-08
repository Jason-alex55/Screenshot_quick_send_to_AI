// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "flameshot.h"
#include "core/flameshotdaemon.h"
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
#include "qhotkey.h"
#endif
#if defined(Q_OS_WIN)
#include <windows.h>
#endif

#if defined(Q_OS_MACOS)
#include <QWindow>
#include <objc/message.h>

namespace {

constexpr long NSApplicationActivationPolicyRegular = 0;
constexpr long NSApplicationActivationPolicyAccessory = 1;

void setActivationPolicy(long policy)
{
    auto sharedApp = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend);
    auto setPolicy = reinterpret_cast<void (*)(id, SEL, long)>(objc_msgSend);
    id nsApp = sharedApp(reinterpret_cast<id>(objc_getClass("NSApplication")),
                         sel_registerName("sharedApplication"));
    setPolicy(nsApp, sel_registerName("setActivationPolicy:"), policy);
}

void setActivationPolicyRegular()
{
    setActivationPolicy(NSApplicationActivationPolicyRegular);
}

void setActivationPolicyAccessory()
{
    setActivationPolicy(NSApplicationActivationPolicyAccessory);
}

constexpr const char* visibleInDockProperty = "_visibleInDock";

} // namespace

#include <CoreGraphics/CoreGraphics.h>
#endif

#include "ai/ailogging.h"
#include "config/cacheutils.h"
#include "config/configresolver.h"
#include "config/configwindow.h"
#include "core/qguiappcurrentscreen.h"
#include "utils/abstractlogger.h"
#include "utils/confighandler.h"
#include "utils/screengrabber.h"
#include "utils/screenshotsaver.h"
#include "widgets/capture/capturewidget.h"
#include "widgets/capturelauncher.h"
#include "widgets/infowindow.h"

#ifdef ENABLE_IMGUR
#include "tools/imgupload/imguploadermanager.h"
#include "tools/imgupload/storages/imguploaderbase.h"
#include "widgets/imguploaddialog.h"
#include "widgets/uploadhistory.h"
#endif

#include <QApplication>
#include <QBuffer>
#include <QCoreApplication>
#include <QClipboard>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QDesktopServices>
#include <QFile>
#include <QDateTime>
#include <QEventLoop>
#include <QMessageBox>
#include <QStandardPaths>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVersionNumber>
#include <QKeySequence>
#include <QStandardPaths>
#include <QScreen>

#if defined(Q_OS_MACOS)
#include <QScreen>
#endif

namespace
{
// Where the unattended smoke replay drops its renderer-side page captures.
QString smokeShotPath(const QString& name)
{
    const QString base =
      QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(base + QStringLiteral("/logs"));
    return base + QStringLiteral("/logs/smoke_") + name +
           QStringLiteral(".png");
}
} // namespace

Flameshot::Flameshot()
  : m_haveExternalWidget(false)
  , m_captureWindow(nullptr)
#if (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
  , m_HotkeyScreenshotCapture(nullptr)
#endif
#if (defined(Q_OS_MACOS) && ENABLE_IMGUR)
  , m_HotkeyScreenshotHistory(nullptr)
#endif
{
    QString StyleSheet = CaptureButton::globalStyleSheet();
    qApp->setStyleSheet(StyleSheet);

#if defined(Q_OS_MACOS)
    // Request Screen Recording permission via the proper CoreGraphics API
    if (!CGPreflightScreenCaptureAccess()) {
        CGRequestScreenCaptureAccess();
    }
#endif
#if (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    // Do not claim Alt+A until the user explicitly enables the takeover.
    refreshScreenshotHotkey();
    connect(ConfigHandler::getInstance(),
            &ConfigHandler::fileChanged,
            this,
            &Flameshot::refreshScreenshotHotkey);
#endif
#if (defined(Q_OS_MACOS) && ENABLE_IMGUR)
    m_HotkeyScreenshotHistory = new QHotkey(
      QKeySequence(ConfigHandler().shortcut("SCREENSHOT_HISTORY")), true, this);
    QObject::connect(m_HotkeyScreenshotHistory,
                     &QHotkey::activated,
                     qApp,
                     [this]() { history(); });
#endif

    initAi();
    // A function-local static is destroyed AFTER QApplication. Release the
    // QWidget/WebView2/SQLite objects while the application is still alive.
    connect(qApp,
            &QCoreApplication::aboutToQuit,
            this,
            &Flameshot::releaseAi);
}

Flameshot::~Flameshot()
{
    releaseAi(); // idempotent: normally already done by aboutToQuit
}

void Flameshot::releaseAi()
{
    // WebView2Host's destructor calls controller->Close(); without an explicit
    // delete the per-provider user data folder stays locked and the next launch
    // can fail with "ENV CREATE FAILED".
    delete m_aiConversationWindow;
    m_aiConversationWindow = nullptr;
    delete m_historyRepository;
    m_historyRepository = nullptr;
    delete m_webProvider;
    m_webProvider = nullptr;

    // A screenshot queued for delayed deletion is still on disk when the
    // process exits inside the 30s grace window. Screenshots are sensitive:
    // never let them survive the session.
    for (const QString& path : m_tempFiles) {
        QFile::remove(path);
    }
    m_tempFiles.clear();
}

void Flameshot::cleanupStaleTempFiles()
{
    const QString base = QStandardPaths::writableLocation(
      QStandardPaths::AppLocalDataLocation);
    const QDir dir(base + QStringLiteral("/temp"));
    if (!dir.exists()) {
        return;
    }
    // Anything older than an hour is left over from a previous run whose
    // delayed-deletion timer never fired.
    const QDateTime cutoff = QDateTime::currentDateTime().addSecs(-3600);
    const QFileInfoList files =
      dir.entryInfoList(QStringList{ QStringLiteral("*.jpg") }, QDir::Files);
    int removed = 0;
    for (const QFileInfo& info : files) {
        if (info.lastModified() < cutoff &&
            QFile::remove(info.absoluteFilePath())) {
            ++removed;
        }
    }
    if (removed > 0) {
        qInfo() << "AIShot: removed stale temp screenshots:" << removed;
    }
}

void Flameshot::initAi()
{
    // Web mode only: the screenshot is sent through the provider's official
    // web page (DeepSeek / Doubao) where the user signs in.
    m_webModeActive = true;

    m_aiConversationWindow = new AiConversationWindow();

    // Register web providers. Each has its own tab and isolated WebView2
    // user data folder (login cookies are not shared).
    const QString base = QStandardPaths::writableLocation(
      QStandardPaths::AppLocalDataLocation);
    m_aiConversationWindow->registerWebProvider(
      { QStringLiteral("deepseek"),
        QStringLiteral("DeepSeek"),
        QStringLiteral("https://chat.deepseek.com"),
        base + QStringLiteral("/webview/deepseek") });
    m_aiConversationWindow->registerWebProvider(
      { QStringLiteral("doubao"),
        QStringLiteral("豆包"),
        QStringLiteral("https://www.doubao.com/chat/"),
        base + QStringLiteral("/webview/doubao") });

    connect(m_aiConversationWindow,
            &AiConversationWindow::webNavigationCompleted,
            this,
            &Flameshot::injectImageIntoWebView);
    connect(m_aiConversationWindow,
            &AiConversationWindow::webProviderSwitched,
            this,
            &Flameshot::handleTargetSwitched);
    connect(m_aiConversationWindow,
            &AiConversationWindow::webFileInjected,
            this,
            [this](const QString& providerId, const QString& result) {
                // Delay deletion: the page reads the injected file
                // asynchronously during upload, so removing it immediately can
                // cause a "corrupt file" error. Give it a grace period.
                const QString filePath = m_pendingWebFilePath;
                QTimer::singleShot(30000, this, [this, filePath]() {
                    QFile::remove(filePath);
                    m_tempFiles.remove(filePath);
                });
                qInfo() << "AIShot file injection result (" << providerId
                        << "):" << result;
            });

    cleanupStaleTempFiles();

    m_historyRepository = new HistoryRepository();
    if (!m_historyRepository->open()) {
        qWarning() << "AIShot: history database unavailable";
    } else {
        // Purge conversations older than the default 7-day retention.
        m_historyRepository->purgeOlderThan(7);
    }
}

void Flameshot::openWebMode()
{
    if (!m_aiConversationWindow) {
        return;
    }
    m_webModeActive = true;
    // Open the default web provider (the leftmost web tab).
    const QString providerId = m_aiConversationWindow->defaultWebProviderId();
    if (providerId.isEmpty()) {
        return;
    }
    // Reuse the existing page. Navigating again would wipe the conversation
    // history, which must survive across screenshots.
    m_aiConversationWindow->openWebProvider(providerId);
}

void Flameshot::runWebSmokeTest()
{
    if (!m_aiConversationWindow) {
        return;
    }
    const QString target = m_aiConversationWindow->defaultTargetId();
    if (target.isEmpty()) {
        AiLog::warn(QStringLiteral("SMOKE: no send target"));
        return;
    }

    AiLog::info(QStringLiteral("SMOKE: round 1 -> %1").arg(target));
    QImage first(400, 240, QImage::Format_RGB888);
    first.fill(QColor(20, 90, 120));
    saveScreenshot(first);
    sendToTarget(target);
    QTimer::singleShot(4000, this, [this, target]() {
        m_aiConversationWindow->captureWebPageTo(
          target, smokeShotPath(QStringLiteral("round1")));
    });

    // Reproduce exactly what a second capture does to the window: park it off
    // the desktop, bring it back, switch to another provider tab and back, then
    // send again. Before the fix round 2 produced no injectFile line at all.
    QTimer::singleShot(9000, this, [this, target]() {
        AiLog::info(QStringLiteral("SMOKE: round 2 - park + tab switch"));
        m_aiConversationWindow->parkOffscreen();
        QTimer::singleShot(700, this, [this, target]() {
            m_aiConversationWindow->restoreFromOffscreen();
            const QString other = target == QStringLiteral("doubao")
                                    ? QStringLiteral("deepseek")
                                    : QStringLiteral("doubao");
            m_aiConversationWindow->activateWebProvider(other);
            QTimer::singleShot(700, this, [this, target]() {
                m_aiConversationWindow->activateWebProvider(target);
                AiLog::info(QStringLiteral("SMOKE: round 2 -> %1").arg(target));
                QImage second(400, 240, QImage::Format_RGB888);
                second.fill(QColor(120, 60, 140));
                saveScreenshot(second);
                sendToTarget(target);
                QTimer::singleShot(4000, this, [this, target]() {
                    m_aiConversationWindow->captureWebPageTo(
                      target, smokeShotPath(QStringLiteral("round2")));
                });

                // Round 3: the user closes the conversation window (WebView2
                // must drop its surface), re-opens it, and takes another
                // screenshot. This is the path that stayed blank before.
                QTimer::singleShot(9000, this, [this, target]() {
                    AiLog::info(
                      QStringLiteral("SMOKE: round 3 - close, re-open, resend"));
                    m_aiConversationWindow->close();
                    QTimer::singleShot(1500, this, [this, target]() {
                        m_aiConversationWindow->showForRequest();
                        QTimer::singleShot(1500, this, [this, target]() {
                            AiLog::info(QStringLiteral("SMOKE: round 3 -> %1")
                                          .arg(target));
                            QImage third(400, 240, QImage::Format_RGB888);
                            third.fill(QColor(200, 160, 40));
                            saveScreenshot(third);
                            sendToTarget(target);
                            QTimer::singleShot(4000, this, [this, target]() {
                                m_aiConversationWindow->captureWebPageTo(
                                  target,
                                  smokeShotPath(QStringLiteral("round3")));
                            });
                            QTimer::singleShot(12000, this, []() {
                                AiLog::info(
                                  QStringLiteral("SMOKE: finished"));
                            });
                        });
                    });
                });
            });
        });
    });
}

void Flameshot::runEscDiagnostic()
{
    AiLog::info(QStringLiteral("ESC-DIAG: begin (capture window is NOT shown)"));
    if (!m_aiConversationWindow) {
        AiLog::warn(QStringLiteral("ESC-DIAG: no conversation window"));
        return;
    }

#ifdef Q_OS_WIN
    auto foregroundTitle = []() -> QString {
        const HWND h = ::GetForegroundWindow();
        if (!h) {
            return QStringLiteral("<none>");
        }
        wchar_t buf[256] = { 0 };
        ::GetWindowTextW(h, buf, 255);
        return QString::fromWCharArray(buf);
    };
    AiLog::info(QStringLiteral("ESC-DIAG: foreground before park = %1")
                  .arg(foregroundTitle()));
    m_aiConversationWindow->parkOffscreen();
    QCoreApplication::processEvents();
    AiLog::info(QStringLiteral("ESC-DIAG: foreground after park = %1")
                  .arg(foregroundTitle()));
#endif

    // Exercise the real chain gui() uses: one Escape, one close.
    auto* capture = new CaptureWidget(CaptureRequest::GRAPHICAL_MODE);
    QPointer<CaptureWidget> guard(capture);
    QObject::connect(capture, &QObject::destroyed, capture, []() {
        AiLog::info(QStringLiteral("ESC-DIAG: capture destroyed"));
    });
    // Same wiring gui() installs: a cancelled capture dismisses the chat window.
    QObject::connect(capture,
                     &CaptureWidget::captureCancelled,
                     this,
                     [this]() {
                         if (m_aiConversationWindow) {
                             m_aiConversationWindow->dismiss();
                         }
                     });

    AiLog::info(QStringLiteral("ESC-DIAG: before, aiOpen=%1 captureAlive=true")
                  .arg(m_aiConversationWindow->isOpen()));

#ifdef Q_OS_WIN
    // Step 1: prove the global hook really fires. It is installed on the
    // (still hidden) capture, so the injected Escape passes through instead of
    // closing anything; we only care about the "observed VK_ESCAPE" log line.
    capture->installEscapeHook();
    QTimer::singleShot(400, this, [this, capture, guard]() {
        INPUT input[2] = {};
        input[0].type = INPUT_KEYBOARD;
        input[0].ki.wVk = VK_ESCAPE;
        input[1].type = INPUT_KEYBOARD;
        input[1].ki.wVk = VK_ESCAPE;
        input[1].ki.dwFlags = KEYEVENTF_KEYUP;
        const UINT sent = SendInput(2, input, sizeof(INPUT));
        AiLog::info(QStringLiteral("ESC-DIAG: SendInput vk_escape sent=%1")
                      .arg(sent));
        QTimer::singleShot(500, this, [this, capture, guard]() {
            capture->removeEscapeHook();
            AiLog::info(QStringLiteral("ESC-DIAG: hook test done"));
            // Step 2: the real contract - one Escape leaves the capture.
            capture->deleteToolWidgetOrClose();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            AiLog::info(
              QStringLiteral("ESC-DIAG: after 1st esc, aiOpen=%1 "
                             "captureAlive=%2")
                .arg(m_aiConversationWindow->isOpen())
                .arg(guard ? QStringLiteral("true")
                           : QStringLiteral("false")));
            AiLog::info(QStringLiteral(
              "ESC-DIAG: done (expect captureAlive=false after a single esc)"));
        });
    });
#else
    capture->deleteToolWidgetOrClose();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    AiLog::info(QStringLiteral("ESC-DIAG: after 1st esc, aiOpen=%1 captureAlive=%2")
                  .arg(m_aiConversationWindow->isOpen())
                  .arg(guard ? QStringLiteral("true") : QStringLiteral("false")));
    AiLog::info(QStringLiteral(
      "ESC-DIAG: done (expect captureAlive=false after a single esc)"));
#endif
}

void Flameshot::handleAiSearch(const QImage& image)
{
    AiLog::debug(
      QStringLiteral("handleAiSearch: image null=%1").arg(image.isNull()));
    if (image.isNull()) {
        return;
    }
    // Web mode only: save the screenshot and send it to the default web
    // provider (the leftmost web tab).
    saveScreenshot(image);
    const QString target =
      m_aiConversationWindow ? m_aiConversationWindow->defaultTargetId()
                             : QString();
    AiLog::debug(
      QStringLiteral("handleAiSearch: default target=%1").arg(target));
    sendToTarget(target);
}

void Flameshot::saveScreenshot(const QImage& image)
{
    // Save the screenshot to a temporary file (web providers need a real file
    // on disk for CDP DOM.setFileInputFiles). Also keep the image in memory so
    // it can be re-sent to other targets when the user switches tabs.
    const QString base = QStandardPaths::writableLocation(
      QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(base + QStringLiteral("/temp"));
    m_pendingWebFilePath =
      base + QStringLiteral("/temp/") +
      QUuid::createUuid().toString(QUuid::WithoutBraces) +
      QStringLiteral(".jpg");

    QImage normalized = image.convertToFormat(QImage::Format_RGB888);
    if (!normalized.save(m_pendingWebFilePath, "JPEG", 90)) {
        qWarning() << "AIShot: failed to save temporary screenshot";
        m_pendingWebFilePath.clear();
        return;
    }
    m_pendingWebImage = image;
    m_tempFiles.insert(m_pendingWebFilePath);
    m_sentProviders.clear(); // new shot: reset which targets have received it
    qInfo() << "AIShot: temp screenshot saved:"
            << QFileInfo(m_pendingWebFilePath).fileName()
            << "size:" << QFileInfo(m_pendingWebFilePath).size();
}

void Flameshot::sendToTarget(const QString& targetId)
{
    if (targetId.isEmpty()) {
        return;
    }
    // Each provider receives the current screenshot only once (DeepSeek appends
    // instead of replacing, so repeated sends would pile up duplicate images).
    if (m_sentProviders.contains(targetId)) {
        // Already got this shot. Only bring its tab to the front: re-navigating
        // would erase the conversation the user is having on that page.
        m_aiConversationWindow->activateWebProvider(targetId);
        m_aiConversationWindow->showForRequest();
        return;
    }
    m_sentProviders.insert(targetId);
    sendImageToProvider(targetId);
}

void Flameshot::sendImageToProvider(const QString& providerId)
{
    if (!m_aiConversationWindow) {
        return;
    }
    // If the previous temp file was already cleaned up, regenerate it.
    if (m_pendingWebFilePath.isEmpty() ||
        !QFile::exists(m_pendingWebFilePath)) {
        if (m_pendingWebImage.isNull()) {
            return;
        }
        const QString base = QStandardPaths::writableLocation(
          QStandardPaths::AppLocalDataLocation);
        QDir().mkpath(base + QStringLiteral("/temp"));
        m_pendingWebFilePath =
          base + QStringLiteral("/temp/") +
          QUuid::createUuid().toString(QUuid::WithoutBraces) +
          QStringLiteral(".jpg");
        QImage normalized =
          m_pendingWebImage.convertToFormat(QImage::Format_RGB888);
        if (!normalized.save(m_pendingWebFilePath, "JPEG", 90)) {
            m_pendingWebFilePath.clear();
            return;
        }
        m_tempFiles.insert(m_pendingWebFilePath);
    }
    // gui() parks the WHOLE conversation window offscreen while the user
    // selects a region. It must be shown again BEFORE any CDP work: injecting
    // into a window that is still outside the desktop silently hangs, which is
    // exactly the "second screenshot shows a blank page" symptom.
    m_aiConversationWindow->showForRequest();

    // Keep the current page alive. The whole point of the web-mode chat is
    // that the user can continue a conversation across screenshots, so an
    // already-loaded provider must NEVER be re-navigated or rebuilt. Only the
    // first open (or the user's explicit Refresh click) creates a new page.
    if (m_aiConversationWindow->isProviderLoaded(providerId)) {
        AiLog::info(QStringLiteral("Flameshot inject: reuse %1").arg(providerId));
        m_aiConversationWindow->activateWebProvider(providerId);
        // Let the window move + tab switch Win32 messages settle before
        // issuing CDP commands. A zero-delay hop is not enough: SetWindowPos
        // on the top-level window and the tab page's show/resize are still in
        // flight, and DOM commands sent into that window are dropped.
        const QString file = m_pendingWebFilePath;
        QTimer::singleShot(120, this, [this, providerId, file]() {
            if (m_aiConversationWindow) {
                m_aiConversationWindow->injectWebFileTo(providerId, file);
            }
        });
    } else {
        AiLog::info(QStringLiteral("Flameshot inject: first load %1")
                  .arg(providerId));
        m_aiConversationWindow->openWebProvider(providerId);
    }
}

void Flameshot::handleTargetSwitched(const QString& targetId)
{
    if (m_pendingWebImage.isNull()) {
        // No shot pending: just bring the tab to the front, keep its history.
        m_aiConversationWindow->activateWebProvider(targetId);
        m_aiConversationWindow->showForRequest();
        return;
    }
    // The user clicked a tab; re-send the pending screenshot to that target.
    sendToTarget(targetId);
}

void Flameshot::injectImageIntoWebView(const QString& providerId,
                                       const QString& url)
{
    AiLog::info(
      QStringLiteral("Flameshot inject via navigationCompleted: %1 %2")
        .arg(providerId, AiLog::safeUrl(url)));
    if (m_pendingWebFilePath.isEmpty() || !m_aiConversationWindow) {
        return;
    }
    // Inject the temp image into the provider that just finished loading.
    m_aiConversationWindow->injectWebFileTo(providerId, m_pendingWebFilePath);
}

Flameshot* Flameshot::instance()
{
    static Flameshot c;
    return &c;
}

void Flameshot::refreshScreenshotHotkey()
{
    applyScreenshotHotkey(false);
}

void Flameshot::applyScreenshotHotkey(bool force)
{
    const QKeySequence shortcut(
      ConfigHandler().shortcut(QStringLiteral("TAKE_SCREENSHOT")));
    const bool isAltA = shortcut == QKeySequence(QStringLiteral("Alt+A"));
    const bool wanted =
      !shortcut.isEmpty() && (!isAltA || ConfigHandler().takeoverAltA());

    if (!wanted) {
        if (m_HotkeyScreenshotCapture != nullptr) {
            delete m_HotkeyScreenshotCapture;
            m_HotkeyScreenshotCapture = nullptr;
            AiLog::info(QStringLiteral("hotkey: released (%1)")
                          .arg(m_hotkeyShortcut));
        }
        m_hotkeyShortcut.clear();
        return;
    }

    const QString name = shortcut.toString();
    // The config file is rewritten during every capture (draw colour, thickness
    // ...), and fileChanged used to tear the QHotkey down and rebuild it each
    // time. That churn can leave Windows holding a registration that no
    // QHotkey object owns any more - Alt+A then looks dead while
    // RegisterHotKey still reports it as taken. Only touch the registration
    // when the binding really changed and the current one is healthy.
    if (!force && m_HotkeyScreenshotCapture != nullptr &&
        m_hotkeyShortcut == name &&
        m_HotkeyScreenshotCapture->isRegistered()) {
        return;
    }

    if (m_HotkeyScreenshotCapture != nullptr) {
        delete m_HotkeyScreenshotCapture;
        m_HotkeyScreenshotCapture = nullptr;
        m_hotkeyShortcut.clear();
    }

    m_HotkeyScreenshotCapture = new QHotkey(shortcut, true, this);
    if (m_HotkeyScreenshotCapture->isRegistered()) {
        m_hotkeyShortcut = name;
        AiLog::info(QStringLiteral("hotkey: %1 registered").arg(name));
    } else {
        // Another program owns the shortcut (or a stale registration from a
        // previous instance is still alive). Say so: silent failure here is
        // exactly the "Alt+A does nothing" symptom.
        AiLog::warn(
          QStringLiteral("hotkey: registration FAILED for %1 (already taken)")
            .arg(name));
    }
    connect(m_HotkeyScreenshotCapture,
            &QHotkey::activated,
            qApp,
            [this]() {
                AiLog::info(QStringLiteral("hotkey: activated"));
                gui();
            });
}

void Flameshot::ensureScreenshotHotkey(int attempt)
{
    if (m_HotkeyScreenshotCapture != nullptr &&
        m_HotkeyScreenshotCapture->isRegistered()) {
        return;
    }
    AiLog::warn(
      QStringLiteral("hotkey: not registered after the capture, re-registering "
                     "(attempt %1)")
        .arg(attempt + 1));
    applyScreenshotHotkey(true);
    if ((m_HotkeyScreenshotCapture == nullptr ||
         !m_HotkeyScreenshotCapture->isRegistered()) &&
        attempt < 3) {
        QTimer::singleShot(500, this, [this, attempt]() {
            ensureScreenshotHotkey(attempt + 1);
        });
    }
}

CaptureWidget* Flameshot::gui(const CaptureRequest& req)
{
    AiLog::info(QStringLiteral("gui: request (capture window %1)")
                  .arg(m_captureWindow != nullptr ? "open" : "none"));
    if (!resolveAnyConfigErrors()) {
        AiLog::warn(QStringLiteral("gui: aborted, config errors unresolved"));
        return nullptr;
    }

    CaptureRequest request = req;
    if (request.captureMode() == CaptureRequest::GRAPHICAL_MODE &&
        request.initialSelection().isNull() &&
        ConfigHandler().saveLastRegion()) {
        request.setInitialSelection(getLastRegion());
    }

#if defined(Q_OS_MACOS)
    // This is required on MacOS because of Mission Control. If you'll switch to
    // another Desktop you cannot take a new screenshot from the tray, you have
    // to switch back to the Flameshot Desktop manually. It is not obvious and a
    // large number of users are confused and report a bug.
    if (m_captureWindow != nullptr) {
        m_captureWindow->close();
        delete m_captureWindow;
        m_captureWindow = nullptr;
    }
#endif

    // AIShot: the second Alt+A has to do exactly what the first one did - put a
    // fresh capture overlay on screen. The old overlay is deliberately NOT
    // closed here: it keeps covering the desktop while the replacement is built
    // from its picture, so the user never sees the desktop flash between the
    // two captures. It is closed once the new overlay is up.
    QPointer<CaptureWidget> previousCapture;
    QPixmap reuseSnapshot;
    QScreen* reuseScreen = nullptr;
    if (m_captureWindow != nullptr) {
        // Bump the token first: destroyed() callbacks from this overlay must be
        // ignored from now on (it is being replaced, not finished).
        ++m_captureToken;
        previousCapture = m_captureWindow;
        reuseSnapshot = previousCapture->originalScreenshot();
        reuseScreen = previousCapture->screen();
        AiLog::warn(
          QStringLiteral("gui: replacing a leftover capture window (visible=%1)")
            .arg(previousCapture->isVisible() ? "true" : "false"));
        m_captureWindow = nullptr;
    }

    if (nullptr == m_captureWindow) {
        // TODO is this unnecessary now?
        int timeout = 5000; // 5 seconds
        const int delay = 100;
        QWidget* modalWidget = nullptr;
        for (; timeout >= 0; timeout -= delay) {
            modalWidget = qApp->activeModalWidget();
            if (nullptr == modalWidget) {
                break;
            }
            modalWidget->close();
            modalWidget->deleteLater();
            QThread::msleep(delay);
        }
        if (0 == timeout) {
            QMessageBox::warning(
              nullptr, tr("Error"), tr("Unable to close active modal widgets"));
            return nullptr;
        }

        // Do NOT hide the AI conversation window before capturing. Hiding its
        // native HWND makes Chromium background every WebView2 renderer, and
        // on the second screenshot those renderers no longer answer CDP
        // commands (blank white page). Instead move the still-visible window
        // completely outside the virtual desktop: it cannot be captured, but
        // WS_VISIBLE / IsVisible never change, so the second capture is in
        // exactly the same state as the first, working one.
        // Background + hard rules: src/ai/docs/INVARIANTS.md
        // Unconditional: an isVisible() guard used to skip the park whenever
        // the window was in a transitional state, which silently brought back
        // the old hide/show behaviour. A park on a non-visible window is
        // harmless (restore() simply puts it back where it was).
        if (m_aiConversationWindow) {
            m_aiConversationWindow->parkOffscreen();
        }
        const quint64 parkGen = m_aiConversationWindow
                                  ? m_aiConversationWindow->parkGeneration()
                                  : 0;
        // Let Win32 process the SetWindowPos before CaptureWidget() grabs the
        // desktop, otherwise a stale frame of the window can be captured.
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

        m_captureCancelled = false;
        // Every capture gets a token; a destroyed() callback that no longer
        // matches the current one belongs to a capture that was replaced by a
        // newer Alt+A and must not touch the chat window.
        const quint64 captureToken = ++m_captureToken;
        m_captureWindow =
          new CaptureWidget(request, true, nullptr, reuseSnapshot, reuseScreen);
        // AIShot: Escape leaves the screenshot AND the AI chat window. The
        // flag is set from the capture's cancel signal and consumed by the
        // destroyed() handler below, which would otherwise restore the parked
        // window and leave the user staring at the chat window again.
        connect(m_captureWindow,
                &CaptureWidget::captureCancelled,
                this,
                [this]() { m_captureCancelled = true; });
        connect(m_captureWindow,
                &CaptureWidget::aiSearchRequested,
                this,
                &Flameshot::handleAiSearch);
        // CaptureWidget has WA_DeleteOnClose. Restore the window when the
        // capture ends - including the "Esc / cancelled" path, where no AI
        // request is sent and showForRequest() would never run.
        connect(m_captureWindow,
                &QObject::destroyed,
                this,
                [this, parkGen, captureToken]() {
                    // AIShot: the capture is over - verify the global shortcut
                    // is still ours. Checked on a timer because this runs
                    // inside ~QObject, and because Windows needs a moment to
                    // settle.
                    QTimer::singleShot(
                      0, this, [this]() { ensureScreenshotHotkey(); });
                    if (captureToken != m_captureToken) {
                        // Alt+A replaced this capture with a new one; the chat
                        // window is parked for the new shot and must stay
                        // parked.
                        AiLog::info(QStringLiteral(
                          "capture destroyed: superseded by a newer capture"));
                        return;
                    }
                    if (!m_aiConversationWindow) {
                        return;
                    }
                    if (m_captureCancelled) {
                        m_captureCancelled = false;
                        AiLog::info(QStringLiteral(
                          "Escape: dismissing the AI window with the capture"));
                        m_aiConversationWindow->dismiss();
                        return;
                    }
                    m_aiConversationWindow->restoreFromOffscreen(parkGen);
                });

#ifdef Q_OS_WIN
        // Hand the old overlay over BEFORE showing this one: it is closed from
        // the first paintEvent, so the desktop never shows through between the
        // two captures.
        if (previousCapture) {
            m_captureWindow->closeReplacedOverlayAfterFirstPaint(previousCapture);
        }
        m_captureWindow->show();
        // A newly shown window has no painted content for ~4-6 ms (measured),
        // and that short window is exactly why the screen flashed only
        // sometimes: it depends on whether a compositor frame lands inside it.
        // Keep the old overlay in front for those milliseconds - it shows the
        // very same picture - and let the replacement come up on first paint.
        if (previousCapture) {
            previousCapture->markReplaced();
            previousCapture->raise();
        }
        // Ensure the capture window takes focus over the (always-on-top) AI
        // conversation window, otherwise it shows "lost focus" and may render
        // blank. Also forces foreground activation at the Win32 level: the AI
        // window is parked offscreen but stays WS_VISIBLE, so Qt's
        // activateWindow() alone may not win it.
        auto forceCaptureFocus = [](QWidget* w) {
            if (!w) {
                return;
            }
            w->raise();
            w->activateWindow();
            w->setFocus(Qt::ActiveWindowFocusReason);
            const HWND hwnd = reinterpret_cast<HWND>(w->winId());
            if (::GetForegroundWindow() != hwnd) {
                if (::SetForegroundWindow(hwnd)) {
                    AiLog::info(QStringLiteral("capture: forced foreground"));
                } else {
                    AiLog::warn(
                      QStringLiteral("capture: SetForegroundWindow failed"));
                }
            }
            ::SetFocus(hwnd);
        };
        // Runs as soon as the first frame is on screen. For a replacement this
        // is what puts it in front of the overlay it replaces - doing it any
        // earlier would show one empty frame, which is the "sometimes flickers"
        // the user reported.
        connect(m_captureWindow,
                &CaptureWidget::firstFramePainted,
                this,
                [w = m_captureWindow, forceCaptureFocus]() {
                    forceCaptureFocus(w);
                });
        // Fallback for a plain capture (and for the case where no paint ever
        // arrives): the overlay must end up with the keyboard either way.
        QTimer::singleShot(
          0, m_captureWindow, [w = m_captureWindow, forceCaptureFocus]() {
              if (!w || w->waitingForFirstFrame()) {
                  return;
              }
              forceCaptureFocus(w);
          });
#elif defined(Q_OS_MACOS)
        if (ConfigHandler().useNativeFullscreen()) {
            m_captureWindow->showFullScreen();
        } else {
            m_captureWindow->show();
        }
        m_captureWindow->activateWindow();
        m_captureWindow->raise();
#else
        m_captureWindow->showFullScreen();
//        m_captureWindow->show(); // For CaptureWidget Debugging under Linux
#endif
#ifndef Q_OS_WIN
        // Windows closes it from the deferred lambda above (once the new
        // overlay is on top); the other platforms show synchronously.
        if (previousCapture) {
            previousCapture->close();
        }
#endif
        return m_captureWindow;
    } else {
        // A capture is already on screen: bring it back to the front instead of
        // ignoring the shortcut. Emitting captureFailed() here (the upstream
        // behaviour) quits the application, which made a second Alt+A look like
        // "the shortcut stopped working".
        AiLog::info(QStringLiteral("gui: capture already open, refocusing"));
        m_captureWindow->raise();
        m_captureWindow->activateWindow();
        m_captureWindow->setFocus(Qt::ActiveWindowFocusReason);
        return m_captureWindow;
    }
}

void Flameshot::screen(CaptureRequest req, const int screenNumber)
{
    if (!resolveAnyConfigErrors()) {
        return;
    }

    bool ok = false;
    QPixmap p;
    QRect geometry;

    if (screenNumber < 0) {
        ScreenGrabber grabber;
        p = grabber.grabEntireDesktop(ok);
        if (ok) {
            QScreen* selectedScreen = grabber.getSelectedScreen();
            if (selectedScreen) {
                geometry = ScreenGrabber().screenGeometry(selectedScreen);
            } else {
                ok = false;
            }
        }
    } else if (screenNumber >= qApp->screens().count()) {
        AbstractLogger() << QObject::tr(
          "Requested screen exceeds screen count");
        ok = false;
    } else {
        // Specific screen number provided - use grabScreen to bypass selector
        QScreen* screen = qApp->screens()[screenNumber];
        p = ScreenGrabber().grabScreen(screen, ok);
        if (ok) {
            geometry = ScreenGrabber().screenGeometry(screen);
        }
    }

    if (ok) {
        QRect region = req.initialSelection();
        if (region.isNull()) {
            region = geometry;
        } else {
            QRect screenGeom = geometry;
            screenGeom.moveTopLeft({ 0, 0 });
            region = region.intersected(screenGeom);
            p = p.copy(region);
        }
        if (req.tasks() & CaptureRequest::PIN) {
            // change geometry for pin task
            req.addPinTask(region);
        }
        exportCapture(p, geometry, req);
    } else {
        emit captureFailed();
    }
}

void Flameshot::full(const CaptureRequest& req)
{
    if (!resolveAnyConfigErrors()) {
        return;
    }

    bool ok = true;
    QPixmap p(ScreenGrabber().grabFullDesktop(ok));
    if (ok) {
        QRect selection; // `flameshot full` does not support region selection
        exportCapture(p, selection, req);
    } else {
        emit captureFailed();
    }
}

void Flameshot::launcher()
{
    if (!resolveAnyConfigErrors()) {
        return;
    }

    if (m_launcherWindow == nullptr) {
        m_launcherWindow = new CaptureLauncher();
    }
    m_launcherWindow->show();
#if defined(Q_OS_MACOS)
    showDockIcon(m_launcherWindow);
#endif
}

void Flameshot::config()
{
    if (!resolveAnyConfigErrors()) {
        return;
    }

    if (m_configWindow == nullptr) {
        m_configWindow = new ConfigWindow();
        m_configWindow->show();
        // Call show() first, otherwise the correct geometry cannot be fetched
        // for centering the window on the screen
        QRect position = m_configWindow->frameGeometry();
        QScreen* currentScreen = QGuiAppCurrentScreen().currentScreen();
        position.moveCenter(currentScreen->availableGeometry().center());
        m_configWindow->move(position.topLeft());
#if defined(Q_OS_MACOS)
        showDockIcon(m_configWindow);
#endif
    }
}

void Flameshot::info()
{
    if (m_infoWindow == nullptr) {
        m_infoWindow = new InfoWindow();
#if defined(Q_OS_MACOS)
        showDockIcon(m_infoWindow);
#endif
    }
}

#ifdef ENABLE_IMGUR
void Flameshot::history()
{
    static UploadHistory* historyWidget = nullptr;
    if (historyWidget == nullptr) {
        historyWidget = new UploadHistory;
        historyWidget->loadHistory();
        connect(historyWidget, &QObject::destroyed, this, []() {
            historyWidget = nullptr;
        });
    }

    historyWidget->show();
    // Call show() first, otherwise the correct geometry cannot be fetched
    // for centering the window on the screen
    QRect position = historyWidget->frameGeometry();
    QScreen* currentScreen = QGuiAppCurrentScreen().currentScreen();
    position.moveCenter(currentScreen->availableGeometry().center());
    historyWidget->move(position.topLeft());

#if defined(Q_OS_MACOS)
    showDockIcon(historyWidget);
#endif
}
#endif

#if defined(Q_OS_MACOS)
void Flameshot::onWindowVisibilityChanged(QWindow::Visibility newVisibility)
{
    auto* qw = qobject_cast<QWindow*>(sender());
    if (!qw) {
        return;
    }

    if (newVisibility == QWindow::Hidden) {
        qw->setProperty(visibleInDockProperty, false);
        --m_dockIconVisibleCount;
        if (m_dockIconVisibleCount == 0) {
            setActivationPolicyAccessory();
        }
    } else {
        bool windowTrackedInDock = qw->property(visibleInDockProperty).toBool();
        if (!windowTrackedInDock) {
            qw->setProperty(visibleInDockProperty, true);
            ++m_dockIconVisibleCount;
            setActivationPolicyRegular();
        }
    }
}

void Flameshot::showDockIcon(QWidget* w)
{
    QWindow* qw = w->windowHandle();
    if (!qw) {
        return;
    }

    connect(qw,
            &QWindow::visibilityChanged,
            this,
            &Flameshot::onWindowVisibilityChanged);
}
#endif

void Flameshot::openSavePath()
{
    QString savePath = ConfigHandler().savePath();
    if (!savePath.isEmpty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(savePath));
    }
}

QVersionNumber Flameshot::getVersion()
{
    return QVersionNumber::fromString(
      QStringLiteral(APP_VERSION).replace("v", ""));
}

void Flameshot::setOrigin(Origin origin)
{
    m_origin = origin;
}

Flameshot::Origin Flameshot::origin()
{
    return m_origin;
}

/**
 * @brief Prompt the user to resolve config errors if necessary.
 * @return Whether errors were resolved.
 */
bool Flameshot::resolveAnyConfigErrors()
{
    bool resolved = true;
    ConfigHandler confighandler;
    if (!confighandler.checkUnrecognizedSettings() ||
        !confighandler.checkSemantics()) {
        auto* resolver = new ConfigResolver();
        QObject::connect(
          resolver, &ConfigResolver::rejected, [resolver, &resolved]() {
              resolved = false;
              resolver->deleteLater();
              if (origin() == CLI) {
                  exit(1);
              }
          });
        QObject::connect(
          resolver, &ConfigResolver::accepted, [resolver, &resolved]() {
              resolved = true;
              resolver->close();
              resolver->deleteLater();
              // Ensure that the dialog is closed before starting capture
              qApp->processEvents();
          });
        resolver->exec();
        qApp->processEvents();
    }
    return resolved;
}

void Flameshot::requestCapture(const CaptureRequest& request)
{
    if (!resolveAnyConfigErrors()) {
        return;
    }

    switch (request.captureMode()) {
        case CaptureRequest::FULLSCREEN_MODE:
            QTimer::singleShot(request.delay(),
                               [this, request] { full(request); });
            break;
        case CaptureRequest::SCREEN_MODE: {
            int&& number = request.data().toInt();
            QTimer::singleShot(request.delay(), [this, request, number]() {
                screen(request, number);
            });
            break;
        }
        case CaptureRequest::GRAPHICAL_MODE: {
            QTimer::singleShot(
              request.delay(), this, [this, request]() { gui(request); });
            break;
        }
        default:
            emit captureFailed();
            break;
    }
}

void Flameshot::exportCapture(const QPixmap& capture,
                              QRect& selection,
                              const CaptureRequest& req)
{
    using CR = CaptureRequest;
    int tasks = req.tasks(), mode = req.captureMode();
    QString path = req.path();

    if (tasks & CR::PRINT_GEOMETRY) {
        QTextStream(stdout)
          << selection.width() << "x" << selection.height() << "+"
          << selection.x() << "+" << selection.y() << "\n";
    }

    if (tasks & CR::PRINT_RAW) {
        QByteArray byteArray;
        QBuffer buffer(&byteArray);
        capture.save(&buffer, "PNG");
        if (QFile file; file.open(stdout, QIODevice::WriteOnly)) {
            file.write(byteArray);
            file.close();
        }
    }

    if (tasks & CR::SAVE) {
        if (req.path().isEmpty()) {
            saveToFilesystemGUI(capture);
        } else {
            saveToFilesystem(capture, path);
        }
    }

    if (tasks & CR::COPY) {
        FlameshotDaemon::copyToClipboard(capture);
    }

    if (tasks & CR::PIN) {
        FlameshotDaemon::createPin(capture, selection);
        if (mode == CR::SCREEN_MODE || mode == CR::FULLSCREEN_MODE) {
            AbstractLogger::info()
              << QObject::tr("Full screen screenshot pinned to screen");
        }
    }

#ifdef ENABLE_IMGUR
    if (tasks & CR::UPLOAD) {
        if (!ConfigHandler().uploadWithoutConfirmation()) {
            auto* dialog = new ImgUploadDialog();
            if (dialog->exec() == QDialog::Rejected) {
                return;
            }
        }

        ImgUploaderBase* widget = ImgUploaderManager().uploader(capture);
        widget->show();
        widget->activateWindow();
        // NOTE: lambda can't capture 'this' because it might be destroyed later
        CR::ExportTask tasks = tasks;
        QObject::connect(
          widget, &ImgUploaderBase::uploadOk, [=, this](const QUrl& url) {
              if (ConfigHandler().copyURLAfterUpload()) {
                  if (!(tasks & CR::COPY)) {
                      FlameshotDaemon::copyToClipboard(
                        url.toString(), tr("URL copied to clipboard."));
                  }
                  widget->showPostUploadDialog();
              }
          });
    }
#endif

    if (!(tasks & CR::UPLOAD)) {
        emit captureTaken(capture);
    }
}

void Flameshot::setExternalWidget(bool b)
{
    m_haveExternalWidget = b;
}
bool Flameshot::haveExternalWidget()
{
    return m_haveExternalWidget;
}

// STATIC ATTRIBUTES
Flameshot::Origin Flameshot::m_origin = Flameshot::DAEMON;
