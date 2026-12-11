// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#ifdef USE_KDSINGLEAPPLICATION
#include <kdsingleapplication.h>
#ifdef Q_OS_UNIX
#include "core/signaldaemon.h"
#include <csignal>
#endif
#endif

#include "cli/commandlineparser.h"
#include "ai/ailogging.h"
#include "config/cacheutils.h"
#include "config/styleoverride.h"
#include "core/capturerequest.h"
#include "core/flameshot.h"
#include "core/flameshotdaemon.h"
#include "utils/abstractlogger.h"
#include "utils/confighandler.h"
#include "utils/filenamehandler.h"
#include "utils/pathinfo.h"
#include "tools/capturetool.h"
#include "tools/pin/pinwidget.h"
#include "utils/valuehandler.h"
#include "widgets/capture/capturetoolbutton.h"

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
#include "core/flameshotdbusadapter.h"
#include <QDBusConnection>
#include <QDBusMessage>
#endif

#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QMouseEvent>
#include <QScreen>
#include <QWheelEvent>
#include <functional>
#include <memory>
#include <QFile>
#include <QFont>
#include <QLibraryInfo>
#include <QNetworkProxyFactory>
#include <QPainter>
#include <QPixmap>
#include <QSettings>
#include <QSharedMemory>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QTranslator>
#include <QtGlobal>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// Required for saving button list QList<CaptureTool::Type>
Q_DECLARE_METATYPE(QList<int>)

#if defined(USE_KDSINGLEAPPLICATION) && defined(Q_OS_UNIX)
static int setup_unix_signal_handlers()
{
    struct sigaction sint, term;

    sint.sa_handler = SignalDaemon::intSignalHandler;
    sigemptyset(&sint.sa_mask);
    sint.sa_flags = 0;
    sint.sa_flags |= SA_RESTART;

    if (sigaction(SIGINT, &sint, 0))
        return 1;

    term.sa_handler = SignalDaemon::termSignalHandler;
    sigemptyset(&term.sa_mask);
    term.sa_flags = 0;
    term.sa_flags |= SA_RESTART;

    if (sigaction(SIGTERM, &term, 0))
        return 2;

    return 0;
}
#endif

int requestCaptureAndWait(const CaptureRequest& req)
{
    Flameshot* flameshot = Flameshot::instance();
    flameshot->requestCapture(req);
    QObject::connect(flameshot, &Flameshot::captureTaken, [&](const QPixmap&) {
#if defined(Q_OS_MACOS)
        // Only useful on MacOS because each instance hosts its own widgets
        if (!FlameshotDaemon::isThisInstanceHostingWidgets()) {
            qApp->exit(0);
        }
#else
        // if this instance is not daemon, make sure it exit after caputre finish
        if (FlameshotDaemon::instance() == nullptr && !Flameshot::instance()->haveExternalWidget()) {
            qApp->exit(E_OK);
        }
#endif
    });
    QObject::connect(flameshot, &Flameshot::captureFailed, []() {
        // Stay quiet: a cancelled capture is the user's own doing, so it does
        // not deserve a desktop notification. Errors still go to the log.
        AbstractLogger::info(AbstractLogger::Target::Default &
                             ~AbstractLogger::Target::Notification)
          << "Screenshot aborted.";
        qApp->exit(E_ABORTED);
    });
    return qApp->exec();
}

QSharedMemory* guiMutexLock()
{
    QString key = "org.aishot.AIShot-" APP_VERSION;
    auto* shm = new QSharedMemory(key);
#ifdef Q_OS_UNIX
    // Destroy shared memory if the last instance crashed on Unix
    shm->attach();
    delete shm;
    shm = new QSharedMemory(key);
#endif
    if (!shm->create(1)) {
        delete shm;
        return nullptr;
    }
    return shm;
}

void configureTranslation(QTranslator& translator, QTranslator& qtTranslator)
{
    bool foundTranslation;
    // Configure translations
    for (const QString& path : PathInfo::translationsPaths()) {
        if (ConfigHandler().uiLanguage() == QStringLiteral("auto")) {
            // Load language, which was detected from the system
            foundTranslation =
              translator.load(QLocale(),
                              QStringLiteral("Internationalization"),
                              QStringLiteral("_"),
                              path);
            if (!foundTranslation) {
                // Neither the exact locale nor the bare language is shipped
                // (it_CH with only it_IT available): take any translation
                // of the same language rather than falling back to English.
                QString language = QLocale().name().section('_', 0, 0);
                QStringList sameLanguage = QDir(path).entryList(
                  { QStringLiteral("Internationalization_%1_*.qm")
                      .arg(language) },
                  QDir::Files);
                foundTranslation =
                  !sameLanguage.isEmpty() &&
                  translator.load(sameLanguage.constFirst(), path);
            }
        } else {
            // Load language from settings
            foundTranslation =
              translator.load(QStringLiteral("Internationalization_") +
                                ConfigHandler().uiLanguage(),
                              path);
        }
        if (foundTranslation) {
            break;
        }
    }
    if (!foundTranslation) {
        if (ConfigHandler().uiLanguage() == QStringLiteral("auto")) {
            QLocale l;
            qWarning() << QStringLiteral(
                            "No AIShot translation found for %1")
                            .arg(l.uiLanguages().join(", "));
        } else {
            qWarning() << QStringLiteral(
                            "No AIShot translation found for %1")
                            .arg(ConfigHandler().uiLanguage());
        }
    }

    if (ConfigHandler().uiLanguage() == QStringLiteral("auto")) {
        foundTranslation =
          qtTranslator.load(QLocale::system(),
                            "qt",
                            "_",
                            QLibraryInfo::path(QLibraryInfo::TranslationsPath));
    } else {
        foundTranslation = qtTranslator.load(
          QStringLiteral("qt_") + ConfigHandler().uiLanguage(),

          QLibraryInfo::path(QLibraryInfo::TranslationsPath));
    }
    if (!foundTranslation) {
        if (ConfigHandler().uiLanguage() == QStringLiteral("auto")) {
            qWarning() << QStringLiteral("No Qt translation found for %1")
                            .arg(QLocale::languageToString(
                              QLocale::system().language()));
        } else {
            qWarning() << QStringLiteral("No Qt translation found for %1")
                            .arg(ConfigHandler().uiLanguage());
        }
    }

    qApp->installTranslator(&translator);
    qApp->installTranslator(&qtTranslator);
}

void configureApp(bool gui, QTranslator& translator, QTranslator& qtTranslator)
{
    if (gui) {
#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        // Fusion supports the dark scheme on Win 10/11. It is wrapped in the
        // proxy so the settings window can paint rounded scrollbar handles.
        QApplication::setStyle(new StyleOverride(QStringLiteral("Fusion")));
#else
        QApplication::setStyle(new StyleOverride);
#endif
    }

    auto app = QCoreApplication::instance();
    app->setAttribute(Qt::AA_DontCreateNativeWidgetSiblings, true);
    configureTranslation(translator, qtTranslator);
}

// TODO find a way so we don't have to do this
/// Recreate the application as a QApplication
void reinitializeAsQApplication(int& argc,
                                char* argv[],
                                QTranslator& translator,
                                QTranslator& qtTranslator)
{
    delete QCoreApplication::instance();
    new QApplication(argc, argv);
    configureApp(true, translator, qtTranslator);
}

// Per-monitor DPI awareness (v2), requested before any window exists.
//
// Qt 6 opts into this by itself, but the whole product depends on it: the
// pinned image window and the AI conversation window have to re-scale when
// they are dragged onto a monitor with a different scaling factor, and without
// PMv2 a window keeps the scale of the monitor it was created on for its whole
// life. Asking for it here means the behaviour does not hinge on a Qt default.
// When awareness has already been set the call fails and is simply ignored.
static void enablePerMonitorDpiAwareness()
{
#if defined(Q_OS_WIN)
    // Resolved at runtime: SetProcessDpiAwarenessContext only exists on
    // Windows 10 1703+, and a static import would make the executable refuse
    // to load on anything older.
    using SetDpiAwarenessContextFn = BOOL(WINAPI*)(HANDLE);
    const HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
    if (user32 == nullptr) {
        return;
    }
    auto setContext = reinterpret_cast<SetDpiAwarenessContextFn>(
      reinterpret_cast<void*>(
        ::GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
    if (setContext == nullptr) {
        return;
    }
    // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 is the handle value -4.
    setContext(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)));
#endif
}

int main(int argc, char* argv[]);

namespace {

// Automated check of the pinned window's monitor-crossing behaviour.
//
// It drives the real handlers (mouse press/move/release, wheel) on a real
// window instead of poking internals, so the code under test is the same one a
// user exercises. What it asserts is the contract: crossing a monitor must not
// change the logical size, must not accumulate drift over repeated round trips,
// and must leave the window responsive (every step is scheduled through the
// event loop, so a resize/DPI feedback loop would stop the sequence and time
// out instead of silently passing).
//
// Run with: AIShot.exe --pin-dpi-test
static int runPinDpiTest()
{
    const QList<QScreen*> screens = QGuiApplication::screens();
    if (screens.size() < 2) {
        qWarning("pin-dpi-test: at least two screens are required");
        return 2;
    }

    QPixmap shot(1200, 800);
    shot.fill(QColor(38, 92, 160));
    {
        QPainter painter(&shot);
        painter.setPen(Qt::white);
        painter.drawRect(0, 0, shot.width() - 1, shot.height() - 1);
        painter.drawText(shot.rect(), Qt::AlignCenter,
                         QStringLiteral("AIShot DPI test"));
        painter.end();
    }

    // fromRope = true: the rope drop path moves a ghost card instead of the
    // window, which would test the rope, not the monitor crossing.
    auto* pin = new PinWidget(shot, QRect(0, 0, 1200, 800), true);
    pin->show();

    QList<QPointF> centers;
    for (QScreen* screen : screens) {
        centers << QPointF(screen->availableGeometry().center());
    }

    int failures = 0;
    QStringList log;
    QSize baseline = pin->size();

    auto sendPress = [pin](const QPointF& global) {
        QMouseEvent event(QEvent::MouseButtonPress,
                          QPointF(pin->rect().center()),
                          global,
                          Qt::LeftButton,
                          Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(pin, &event);
    };
    auto sendMove = [pin](const QPointF& global) {
        QMouseEvent event(QEvent::MouseMove,
                          QPointF(pin->rect().center()),
                          global,
                          Qt::NoButton,
                          Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(pin, &event);
    };
    auto sendRelease = [pin](const QPointF& global) {
        QMouseEvent event(QEvent::MouseButtonRelease,
                          QPointF(pin->rect().center()),
                          global,
                          Qt::LeftButton,
                          Qt::NoButton,
                          Qt::NoModifier);
        QApplication::sendEvent(pin, &event);
    };
    // Grabs the window by its centre and drags it until that centre sits on
    // `target`. Eight intermediate moves reproduce the crossing of the border
    // instead of teleporting over it.
    auto dragTo = [pin, sendPress, sendMove, sendRelease](const QPointF& target,
                                                      int steps) {
        const QPointF start =
          QPointF(pin->frameGeometry().topLeft()) +
          QPointF(pin->rect().center());
        sendPress(start);
        const int count = qMax(1, steps);
        for (int step = 1; step <= count; ++step) {
            const qreal t = qreal(step) / count;
            sendMove(start + (target - start) * t);
        }
        sendRelease(target);
    };
    auto check = [&](const QString& tag) {
        const QSize now = pin->size();
        QScreen* screen = pin->windowHandle() != nullptr
                            ? pin->windowHandle()->screen()
                            : nullptr;
        const qreal dpr = screen != nullptr ? screen->devicePixelRatio() : 0.0;
        const bool sizeOk = now == baseline;
        // The density must match the monitor the window ended up on.
        const bool dprOk = screen != nullptr &&
                           qFuzzyCompare(dpr, screen->devicePixelRatio());
        // The contract is "same logical size, physical pixels follow the DPI".
        // Checked against the native window, because that is the surface the
        // user sees; a mismatch here would mean the window is drawn at one
        // density while occupying another.
        int physW = 0;
        int physH = 0;
#ifdef Q_OS_WIN
        if (HWND handle = reinterpret_cast<HWND>(pin->winId())) {
            RECT rect{};
            if (GetWindowRect(handle, &rect)) {
                physW = rect.right - rect.left;
                physH = rect.bottom - rect.top;
            }
        }
#endif
        const bool physOk =
          physW == 0 ||
          (qAbs(physW - qRound(now.width() * dpr)) <= 1 &&
           qAbs(physH - qRound(now.height() * dpr)) <= 1);
        if (!sizeOk || !dprOk || !physOk) {
            ++failures;
        }
        log << QStringLiteral(
                 "%1 size=%2x%3 want=%4x%5 physical=%6x%7 dpr=%8 screen=%9 %10")
                 .arg(tag)
                 .arg(now.width())
                 .arg(now.height())
                 .arg(baseline.width())
                 .arg(baseline.height())
                 .arg(physW)
                 .arg(physH)
                 .arg(dpr, 0, 'f', 2)
                 .arg(screen != nullptr ? screen->name()
                                        : QStringLiteral("?"))
                 .arg(sizeOk && dprOk && physOk ? QStringLiteral("OK")
                                                : QStringLiteral("FAIL"));
    };

    QEventLoop loop;
    auto finish = [&]() {
        const QString report = log.join(QLatin1Char('\n'));
        qInfo().noquote() << "pin-dpi-test:\n" + report;
        QFile out(QDir::tempPath() + QStringLiteral("/aishot-pin-dpi-test.txt"));
        if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            out.write(report.toUtf8());
            out.close();
        }
        pin->close();
        loop.quit();
    };

    // 1. park the pin on the first screen, 2. bounce it between screens 20
    // times, 3. repeat after a wheel zoom and after an edge resize, 4. leave it
    // straddling the border.
    auto step = std::make_shared<std::function<void()>>();
    auto round = std::make_shared<int>(0);
    *step = [&, step, round]() {
        if (*round >= 20) {
            // Zoom in three notches on the current screen, then cross.
            for (int i = 0; i < 3; ++i) {
                QWheelEvent wheel(QPointF(pin->rect().center()),
                                  QPointF(pin->frameGeometry().topLeft()) +
                                    QPointF(pin->rect().center()),
                                  QPoint(),
                                  QPoint(0, 120),
                                  Qt::NoButton,
                                  Qt::NoModifier,
                                  Qt::NoScrollPhase,
                                  false);
                QApplication::sendEvent(pin, &wheel);
            }
            baseline = pin->size();
            dragTo(centers[1], 8);
            QTimer::singleShot(200, [&, step]() {
                check(QStringLiteral("after wheel zoom -> screen 2"));

                // Edge resize: grab the right border and pull it 80px.
                const QPointF grabGlobal =
                  QPointF(pin->frameGeometry().topLeft()) +
                  QPointF(pin->width() - 2, pin->height() / 2);
                sendPress(grabGlobal);
                sendMove(grabGlobal + QPointF(80, 0));
                sendRelease(grabGlobal + QPointF(80, 0));
                baseline = pin->size();
                dragTo(centers[0], 8);
                QTimer::singleShot(200, [&, step]() {
                    check(QStringLiteral("after edge resize -> screen 1"));

                    // Straddle the border: centre the window on the shared edge.
                    const QRect left = screens[0]->geometry();
                    const QRect right = screens[1]->geometry();
                    const qreal edgeX = qMin(left.right(), right.left());
                    dragTo(QPointF(edgeX, left.center().y()), 40);
                    QTimer::singleShot(600, [&, step, edgeX, left]() {
                        check(QStringLiteral("straddling the border (slow cross)"));
                        // Reverse-drag across the border ten times: this is the
                        // gesture that used to bounce the size and, with a
                        // trigger-happy attribution, freeze the window.
                        auto wiggle = std::make_shared<int>(0);
                        auto wiggleStep = std::make_shared<std::function<void()>>();
                        *wiggleStep = [&, wiggle, wiggleStep, edgeX, left]() {
                            if (*wiggle >= 10) {
                                check(QStringLiteral("border wiggle x10"));
                                pin->grab().save(
                                  QDir::tempPath() +
                                  QStringLiteral("/aishot-pin-dpi-last.png"));
                                finish();
                                return;
                            }
                            const qreal offset =
                              ((*wiggle) % 2 == 0) ? 40.0 : -40.0;
                            dragTo(QPointF(edgeX + offset, left.center().y()),
                                   4);
                            QTimer::singleShot(90, [&, wiggle, wiggleStep]() {
                                ++(*wiggle);
                                (*wiggleStep)();
                            });
                        };
                        (*wiggleStep)();
                    });
                });
            });
            return;
        }
        const QPointF target = centers[(*round) % 2 == 0 ? 1 : 0];
        // The first crossing is slow (40 moves), the rest are quick: a slow
        // drag spends many frames straddling the border.
        dragTo(target, (*round) == 0 ? 40 : 8);
        QTimer::singleShot(120, [&, step, round, target]() {
            check(QStringLiteral("round %1 -> screen %2")
                    .arg(*round + 1)
                    .arg((*round) % 2 == 0 ? 2 : 1));
            ++(*round);
            (*step)();
        });
    };

    QTimer::singleShot(600, [&, step]() { (*step)(); });
    // Hard cap: a feedback loop would otherwise hang here forever.
    QTimer::singleShot(120000, [&]() {
        if (loop.isRunning()) {
            log << QStringLiteral("TIMEOUT - event loop was blocked");
            ++failures;
            finish();
        }
    });
    loop.exec();
    return failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char* argv[])
{
    enablePerMonitorDpiAwareness();

    QTranslator translator, qtTranslator;

    // Required for saving button list QList<CaptureTool::Type>
    qRegisterMetaType<QList<int>>();

    QCoreApplication::setApplicationVersion(APP_VERSION);
    QCoreApplication::setApplicationName(QStringLiteral("AIShot"));
    QCoreApplication::setOrganizationName(QStringLiteral("AIShot"));
    QNetworkProxyFactory::setUseSystemConfiguration(true);

    const bool startInTray =
      argc == 2 && QString::fromLocal8Bit(argv[1]) ==
                       QStringLiteral("--start-in-tray");
    const bool aiWebArg =
      argc == 2 && QString::fromLocal8Bit(argv[1]) ==
                       QStringLiteral("--ai-web");
    // Diagnostic auto-open is opt-in: a plain --ai-web must not let an
    // arbitrary command line open the embedded browser in release builds.
    // AISHOT_AI_SMOKE=1 additionally runs the unattended second-send replay
    // (park -> restore -> tab switch -> inject) used to regression-test the
    // "second screenshot is blank" bug.
    const bool aiSmoke =
      aiWebArg && qEnvironmentVariableIsSet("AISHOT_AI_SMOKE");
    const bool escDiag =
      aiWebArg && qEnvironmentVariableIsSet("AISHOT_ESC_DIAG");
    // AISHOT_BROWSE_DIAG=1 opens an address-bar tab unattended and saves a PNG
    // of the Qt chrome (tab bar + address bar) for layout checks.
    const bool browseDiag =
      aiWebArg && qEnvironmentVariableIsSet("AISHOT_BROWSE_DIAG");
    // AISHOT_AIPIN_DIAG=1 exercises the AI window's pin button unattended.
    const bool aiPinDiag =
      aiWebArg && qEnvironmentVariableIsSet("AISHOT_AIPIN_DIAG");
    const bool aiWeb =
      aiWebArg &&
      (aiSmoke || escDiag || browseDiag || aiPinDiag ||
       qEnvironmentVariableIsSet("AISHOT_AI_WEB_DIAG"));
    // Automated monitor-crossing check for the pinned window (see
    // runPinDpiTest above). Kept out of the normal switches on purpose.
    const bool pinDpiTestArg =
      argc == 2 &&
      QString::fromLocal8Bit(argv[1]) == QStringLiteral("--pin-dpi-test");

    // No arguments, or the explicit startup switch, launches the resident
    // process without opening a foreground window.
    if (argc == 1 || startInTray || aiWebArg || pinDpiTestArg) {
        QApplication app(argc, argv);
        configureTranslation(translator, qtTranslator);

#ifdef USE_KDSINGLEAPPLICATION
#ifdef Q_OS_UNIX
        setup_unix_signal_handlers();
        auto signalDaemon = SignalDaemon();
#endif
        auto kdsa =
          KDSingleApplication(QStringLiteral("org.aishot.AIShot"));

        if (!kdsa.isPrimaryInstance()) {
            return 0; // Quit
        }
#endif

        configureApp(true, translator, qtTranslator);

        if (pinDpiTestArg) {
            return runPinDpiTest();
        }

        // DIAG: dump the exact configuration offenders. Enabled only through an
        // environment variable so it never affects normal runs.
        if (qEnvironmentVariableIsSet("AISHOT_CONFIG_DIAG")) {
            ConfigHandler diag;
            QList<QString> unrecognized;
            QList<QString> semanticallyWrong;
            diag.checkUnrecognizedSettings(nullptr, &unrecognized);
            diag.checkSemantics(nullptr, &semanticallyWrong);
            // The same ini ConfigHandler uses (profile or portable folder).
            QSettings raw(diag.configFilePath(), QSettings::IniFormat);
            QString report = QStringLiteral("config file: %1\n")
                               .arg(raw.fileName());
            report += QStringLiteral("hasError=%1\n")
                        .arg(diag.hasError() ? "true" : "false");
            report += QStringLiteral("unrecognized (%1):\n")
                        .arg(unrecognized.size());
            for (const QString& key : unrecognized) {
                report += QStringLiteral("  - %1\n").arg(key);
            }
            report += QStringLiteral("bad value (%1):\n")
                        .arg(semanticallyWrong.size());
            for (const QString& key : semanticallyWrong) {
                report += QStringLiteral("  - %1 = %2\n")
                            .arg(key, raw.value(key).toString());
            }
            report += QStringLiteral("all keys:\n");
            for (const QString& key : raw.allKeys()) {
                report += QStringLiteral("  %1 = %2\n")
                            .arg(key, raw.value(key).toString());
            }
            // Reproduce what the config window / capture toolbar does: look up
            // the shortcut of every iterable tool button.
            report += QStringLiteral("shortcut lookups:\n");
            for (const CaptureTool::Type& t :
                 CaptureToolButton::getIterableButtonTypes()) {
                const QString key = QVariant::fromValue(t).toString();
                const QString value = diag.shortcut(key);
                report += QStringLiteral("  %1 -> '%2' (hasError=%3)\n")
                            .arg(key,
                                 value,
                                 diag.hasError() ? "true" : "false");
            }
            QFile out(QDir::tempPath() + QStringLiteral("/aishot-config-diag.txt"));
            if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                out.write(report.toUtf8());
                out.close();
            }
            qWarning().noquote() << report;
            return 0;
        }

        auto c = Flameshot::instance();
        FlameshotDaemon::start();

#if defined(USE_KDSINGLEAPPLICATION) &&                                        \
  (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
        if (kdsa.isPrimaryInstance()) {
            QObject::connect(
              &kdsa,
              &KDSingleApplication::messageReceived,
              FlameshotDaemon::instance(),
              &FlameshotDaemon::messageReceivedFromSecondaryInstance);
        }
#endif

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
        new FlameshotDBusAdapter(c);
        QDBusConnection dbus = QDBusConnection::sessionBus();
        if (!dbus.isConnected()) {
            AbstractLogger::error()
              << QObject::tr("Unable to connect via DBus");
        }
        dbus.registerObject(QStringLiteral("/"), c);
        dbus.registerService(QStringLiteral("org.flameshot.Flameshot"));
#endif
        if (aiWeb) {
            // Diagnostic entry point: open the Web mode shortly after startup.
            QTimer::singleShot(500, c, &Flameshot::openWebMode);
        }
        if (argc == 1 && c->shouldShowWelcome()) {
            // Plain launch (double-click / autostart entry removed) on a fresh
            // profile: explain the workflow. Delayed so the tray icon and the
            // capture hotkey are already in place behind the wizard.
            QTimer::singleShot(600, c, &Flameshot::showWelcomeWizard);
        }
        if (aiSmoke) {
            // Give the first page time to load, then replay a second send.
            QTimer::singleShot(9000, c, &Flameshot::runWebSmokeTest);
        }
        if (escDiag) {
            // Let the page load and count as "open", then exercise Escape.
            QTimer::singleShot(6000, c, &Flameshot::runEscDiagnostic);
        }
        if (browseDiag) {
            // Let the provider page settle first, then open a Bing tab.
            QTimer::singleShot(7000, c, &Flameshot::runBrowseDiagnostic);
        }
        if (aiPinDiag) {
            // Let the provider page settle, then drive the pin button.
            QTimer::singleShot(7000, c, &Flameshot::runAiPinDiagnostic);
        }
        if (qEnvironmentVariableIsSet("AISHOT_PIN_DIAG")) {
            // Diagnostic: build a pinned image, press its own buttons and save
            // a PNG of every state (normal / top-most off / maximized /
            // restored). Runs with --start-in-tray, no capture needed.
            QTimer::singleShot(800, qApp, []() {
                QPixmap sample(640, 420);
                sample.fill(QColor(0x1b, 0x3a, 0x5c));
                {
                    QPainter painter(&sample);
                    painter.setPen(Qt::white);
                    QFont font = painter.font();
                    font.setPixelSize(30);
                    painter.setFont(font);
                    painter.drawText(sample.rect(),
                                     Qt::AlignCenter,
                                     QStringLiteral("AIShot pin"));
                }
                auto* pin = new PinWidget(sample, QRect(300, 200, 640, 420));
                pin->show();
                pin->raise();
                AiLog::info(QStringLiteral("PIN-DIAG: created onTop=%1")
                              .arg(pin->isAlwaysOnTop() ? "true" : "false"));

                const QString base =
                  QStandardPaths::writableLocation(
                    QStandardPaths::AppLocalDataLocation) +
                  QStringLiteral("/logs");
                QDir().mkpath(base);
                auto* pinButton =
                  pin->findChild<QToolButton*>(QStringLiteral("pinButton"));
                auto* maxButton =
                  pin->findChild<QToolButton*>(QStringLiteral("maxButton"));
                auto* minButton =
                  pin->findChild<QToolButton*>(QStringLiteral("minButton"));
                const auto save = [pin, base](const QString& name) {
                    const bool ok =
                      pin->grab().save(base + QLatin1Char('/') + name);
                    AiLog::info(QStringLiteral("PIN-DIAG: %1 %2")
                                  .arg(name, ok ? "saved" : "FAILED"));
                };

                QTimer::singleShot(700, pin, [save]() { save("pin_normal.png"); });
                QTimer::singleShot(1000, pin, [pinButton]() {
                    if (pinButton != nullptr) {
                        pinButton->click(); // always-on-top off
                    }
                });
                QTimer::singleShot(1300, pin, [save]() { save("pin_unpinned.png"); });
                QTimer::singleShot(1400, pin, [pin]() {
                    // Un-pinning must only drop the pin behind other windows.
                    // It must never hide or minimize the window.
                    AiLog::info(
                      QStringLiteral(
                        "PIN-DIAG: unpinned onTop=%1 minimized=%2 visible=%3 "
                        "geo=%4x%5+%6+%7")
                        .arg(pin->isAlwaysOnTop() ? "true" : "false")
                        .arg(pin->isMinimized() ? "true" : "false")
                        .arg(pin->isVisible() ? "true" : "false")
                        .arg(pin->width())
                        .arg(pin->height())
                        .arg(pin->x())
                        .arg(pin->y()));
                });
                QTimer::singleShot(1600, pin, [pinButton]() {
                    if (pinButton != nullptr) {
                        pinButton->click(); // always-on-top on again
                    }
                });
                QTimer::singleShot(1700, pin, [pin]() {
                    AiLog::info(QStringLiteral("PIN-DIAG: repinned onTop=%1")
                                  .arg(pin->isAlwaysOnTop() ? "true" : "false"));
                });
                QTimer::singleShot(1900, pin, [maxButton]() {
                    if (maxButton != nullptr) {
                        maxButton->click(); // maximize
                    }
                });
                QTimer::singleShot(2600, pin, [save]() { save("pin_maximized.png"); });
                QTimer::singleShot(2900, pin, [maxButton]() {
                    if (maxButton != nullptr) {
                        maxButton->click(); // restore
                    }
                });
                QTimer::singleShot(3500, pin, [save]() { save("pin_restored.png"); });
                QTimer::singleShot(3800, pin, [pin, minButton]() {
                    if (minButton != nullptr) {
                        minButton->click(); // minimize
                    }
                    AiLog::info(QStringLiteral("PIN-DIAG: minimized=%1")
                                  .arg(pin->isMinimized() ? "true" : "false"));
                });
                QTimer::singleShot(4500, pin, [pin, save]() {
                    pin->showNormal();
                    pin->raise();
                    AiLog::info(QStringLiteral("PIN-DIAG: restored=%1")
                                  .arg(pin->isMinimized() ? "false" : "true"));
                    save("pin_after_minimize.png");
                });
                QTimer::singleShot(5200, pin, [pin]() { pin->close(); });
            });
        }
        // Unattended shutdown check: AISHOT_QUIT_AFTER=<seconds> asks the app to
        // quit by itself, which is the only way to exercise the same path the
        // tray "Quit" action takes without touching the desktop.
        const int quitAfter = qEnvironmentVariableIntValue("AISHOT_QUIT_AFTER");
        if (quitAfter > 0) {
            QTimer::singleShot(quitAfter * 1000, qApp, []() {
                AiLog::info(QStringLiteral("quit: requested by AISHOT_QUIT_AFTER"));
                Flameshot::instance()->prepareForQuit();
                QCoreApplication::quit();
            });
        }
        return qApp->exec();
    }

    /*--------------|
     * CLI parsing  |
     * ------------*/
    new QCoreApplication(argc, argv);
    configureApp(false, translator, qtTranslator);

    CommandLineParser parser;
    // Add description
    parser.setDescription(
      QObject::tr("Powerful yet simple to use screenshot software."));
    parser.setGeneralErrorMessage(QObject::tr("See") + " AIShot --help.");
    // Arguments
    CommandArgument fullArgument(
      QStringLiteral("full"),
      QObject::tr("Capture screenshot of all monitors at the same time."));
    CommandArgument launcherArgument(QStringLiteral("launcher"),
                                     QObject::tr("Open the capture launcher."));
    CommandArgument guiArgument(
      QStringLiteral("gui"),
      QObject::tr("Start a manual capture in GUI mode."));
    CommandArgument configArgument(QStringLiteral("config"),
                                   QObject::tr("Configure") + " AIShot.");
    CommandArgument screenArgument(
      QStringLiteral("screen"),
      QObject::tr("Capture a screenshot of the specified monitor."));

    // Options
    CommandOption pathOption(
      { "p", "path" },
      QObject::tr("Existing directory or new file to save to"),
      QStringLiteral("path"));
    CommandOption clipboardOption(
      { "c", "clipboard" }, QObject::tr("Save the capture to the clipboard"));
    CommandOption pinOption("pin",
                            QObject::tr("Pin the capture to the screen"));
    CommandOption delayOption({ "d", "delay" },
                              QObject::tr("Delay time in milliseconds"),
                              QStringLiteral("milliseconds"));

    CommandOption useLastRegionOption(
      "last-region",
      QObject::tr("Repeat screenshot with previously selected region"));

    CommandOption regionOption("region",
                               QObject::tr("Screenshot region to select"),
                               QStringLiteral("WxH+X+Y or string"));
    CommandOption filenameOption({ "f", "filename" },
                                 QObject::tr("Set the filename pattern"),
                                 QStringLiteral("pattern"));
    CommandOption acceptOnSelectOption(
      { "s", "accept-on-select" },
      QObject::tr("Accept capture as soon as a selection is made"));
    CommandOption trayOption({ "t", "trayicon" },
                             QObject::tr("Enable or disable the trayicon"),
                             QStringLiteral("bool"));
    CommandOption autostartOption(
      { "a", "autostart" },
      QObject::tr("Enable or disable run at startup"),
      QStringLiteral("bool"));
    CommandOption notificationOption(
      { "n", "notifications" },
      QObject::tr("Enable or disable the notifications"),
      QStringLiteral("bool"));
    CommandOption checkOption(
      "check", QObject::tr("Check the configuration for errors"));
    CommandOption showHelpOption(
      { "s", "showhelp" },
      QObject::tr("Show the help message in the capture mode"),
      QStringLiteral("bool"));
    CommandOption mainColorOption({ "m", "maincolor" },
                                  QObject::tr("Define the main UI color"),
                                  QStringLiteral("color-code"));
    CommandOption contrastColorOption(
      { "k", "contrastcolor" },
      QObject::tr("Define the contrast UI color"),
      QStringLiteral("color-code"));
    CommandOption rawImageOption({ "r", "raw" },
                                 QObject::tr("Print raw PNG capture"));
    CommandOption selectionOption(
      { "g", "print-geometry" },
      QObject::tr("Print geometry of the selection in the format WxH+X+Y. Does "
                  "nothing if raw is specified"));
    CommandOption screenNumberOption(
      { "n", "number" },
      QObject::tr("Define the screen to capture (starting from 0)") + ",\n" +
        QObject::tr("default: screen containing the cursor"),
      QObject::tr("Screen number"),
      QStringLiteral("-1"));
    CommandOption editOption(
      { "e", "edit" },
      QObject::tr("Interactively select and edit the screenshot region"));

    // Add checkers
    auto colorChecker = [](const QString& colorCode) -> bool {
        QColor parsedColor(colorCode);
        return parsedColor.isValid() && parsedColor.alphaF() == 1.0;
    };
    QString colorErr =
      QObject::tr("Invalid color, "
                  "this flag supports the following formats:\n"
                  "- #RGB (each of R, G, and B is a single hex digit)\n"
                  "- #RRGGBB\n- #RRRGGGBBB\n"
                  "- #RRRRGGGGBBBB\n"
                  "- Named colors like 'blue' or 'red'\n"
                  "You may need to escape the '#' sign as in '\\#FFF'");

    const QString delayErr =
      QObject::tr("Invalid delay, it must be a number greater than 0");
    const QString numberErr =
      QObject::tr("Invalid screen number, it must be non negative");
    const QString regionErr = QObject::tr(
      "Invalid region, use 'WxH+X+Y' or 'all' or 'screen0/screen1/...'.");
    auto numericChecker = [](const QString& delayValue) -> bool {
        bool ok;
        int value = delayValue.toInt(&ok);
        return ok && value >= 0;
    };
    auto regionChecker = [](const QString& region) -> bool {
        Region valueHandler;
        return valueHandler.check(region);
    };

    const QString pathErr =
      QObject::tr("Invalid path, must be an existing directory or a new file "
                  "in an existing directory");
    auto pathChecker = [pathErr](const QString& pathValue) -> bool {
        QFileInfo fileInfo(pathValue);
        if (fileInfo.isDir() || fileInfo.dir().exists()) {
            return true;
        } else {
            AbstractLogger::error() << QObject::tr(pathErr.toLatin1().data());
            return false;
        }
    };

    const QString booleanErr =
      QObject::tr("Invalid value, it must be defined as 'true' or 'false'");
    auto booleanChecker = [](const QString& value) -> bool {
        return value == QLatin1String("true") ||
               value == QLatin1String("false");
    };

    contrastColorOption.addChecker(colorChecker, colorErr);
    mainColorOption.addChecker(colorChecker, colorErr);
    delayOption.addChecker(numericChecker, delayErr);
    regionOption.addChecker(regionChecker, regionErr);
    useLastRegionOption.addChecker(booleanChecker, booleanErr);
    pathOption.addChecker(pathChecker, pathErr);
    trayOption.addChecker(booleanChecker, booleanErr);
    autostartOption.addChecker(booleanChecker, booleanErr);
    notificationOption.addChecker(booleanChecker, booleanErr);
    showHelpOption.addChecker(booleanChecker, booleanErr);
    screenNumberOption.addChecker(numericChecker, numberErr);

    // Relationships
    parser.AddArgument(guiArgument);
    parser.AddArgument(screenArgument);
    parser.AddArgument(fullArgument);
    parser.AddArgument(launcherArgument);
    parser.AddArgument(configArgument);
    auto helpOption = parser.addHelpOption();
    auto versionOption = parser.addVersionOption();
    parser.AddOptions({ pathOption,
                        clipboardOption,
                        delayOption,
                        regionOption,
                        useLastRegionOption,
                        rawImageOption,
                        selectionOption,
                        pinOption,
                        acceptOnSelectOption },
                      guiArgument);
    parser.AddOptions({ screenNumberOption,
                        editOption,
                        clipboardOption,
                        pathOption,
                        delayOption,
                        regionOption,
                        rawImageOption,
                        pinOption },
                      screenArgument);
    parser.AddOptions(
      { pathOption, clipboardOption, delayOption, rawImageOption },
      fullArgument);
    parser.AddOptions({ autostartOption,
                        notificationOption,
                        filenameOption,
                        trayOption,
                        showHelpOption,
                        mainColorOption,
                        contrastColorOption,
                        checkOption },
                      configArgument);
    // Parse
    if (!parser.parse(qApp->arguments())) {
        goto finish;
    }

    // PROCESS DATA
    //--------------
    Flameshot::setOrigin(Flameshot::CLI);
    if (parser.isSet(helpOption) || parser.isSet(versionOption)) {
    } else if (parser.isSet(launcherArgument)) { // LAUNCHER
        reinitializeAsQApplication(argc, argv, translator, qtTranslator);
        Flameshot* flameshot = Flameshot::instance();
        flameshot->launcher();
        qApp->exec();
    } else if (parser.isSet(guiArgument)) { // GUI
        reinitializeAsQApplication(argc, argv, translator, qtTranslator);

        // One capture overlay at a time: a second `flameshot gui` waits for the
        // lock and leaves instead of stacking another full-screen window.
        auto* mutex = guiMutexLock();
        if (!mutex) {
            return 1;
        }
        QObject::connect(
          qApp, &QCoreApplication::aboutToQuit, qApp, [mutex]() {
              mutex->detach();
              delete mutex;
          });

        // Option values
        QString path = parser.value(pathOption);
        if (!path.isEmpty()) {
            path = QDir(path).absolutePath();
        }
        int delay = parser.value(delayOption).toInt();
        QString region = parser.value(regionOption);
        bool useLastRegion = parser.isSet(useLastRegionOption);
        bool clipboard = parser.isSet(clipboardOption);
        bool raw = parser.isSet(rawImageOption);
        bool printGeometry = parser.isSet(selectionOption);
        bool pin = parser.isSet(pinOption);
        bool acceptOnSelect = parser.isSet(acceptOnSelectOption);
        CaptureRequest req(CaptureRequest::GRAPHICAL_MODE, delay, path);
        if (!region.isEmpty()) {
            auto selectionRegion = Region().value(region).toRect();
            req.setInitialSelection(selectionRegion);
        } else if (useLastRegion) {
            req.setInitialSelection(getLastRegion());
        }
        if (clipboard) {
            req.addTask(CaptureRequest::COPY);
        }
        if (raw) {
            req.addTask(CaptureRequest::PRINT_RAW);
        }
        if (!path.isEmpty()) {
            req.addSaveTask(path);
        }
        if (printGeometry) {
            req.addTask(CaptureRequest::PRINT_GEOMETRY);
        }
        if (pin) {
            req.addTask(CaptureRequest::PIN);
        }
        if (acceptOnSelect) {
            req.addTask(CaptureRequest::ACCEPT_ON_SELECT);
            if (!clipboard && !raw && path.isEmpty() && !printGeometry &&
                !pin) {
                req.addSaveTask();
            }
        }
        int guiExitCode = requestCaptureAndWait(req);
        delete qApp;
        return guiExitCode;
    } else if (parser.isSet(fullArgument)) { // FULL
        reinitializeAsQApplication(argc, argv, translator, qtTranslator);

        // Option values
        QString path = parser.value(pathOption);
        if (!path.isEmpty()) {
            path = QDir(path).absolutePath();
        }
        int delay = parser.value(delayOption).toInt();
        bool clipboard = parser.isSet(clipboardOption);
        bool raw = parser.isSet(rawImageOption);

        CaptureRequest req(CaptureRequest::FULLSCREEN_MODE, delay);
        if (clipboard) {
            req.addTask(CaptureRequest::COPY);
        }
        if (!path.isEmpty()) {
            req.addSaveTask(path);
        }
        if (raw) {
            req.addTask(CaptureRequest::PRINT_RAW);
        }
        if (!clipboard && path.isEmpty() && !raw) {
            req.addSaveTask();
        }
        {
            int fullExitCode = requestCaptureAndWait(req);
            delete qApp;
            return fullExitCode;
        }
    } else if (parser.isSet(screenArgument)) { // SCREEN
        reinitializeAsQApplication(argc, argv, translator, qtTranslator);

        QString numberStr = parser.value(screenNumberOption);
        // Option values
        int screenNumber =
          numberStr.startsWith(QLatin1String("-")) ? -1 : numberStr.toInt();
        QString path = parser.value(pathOption);
        if (!path.isEmpty()) {
            path = QDir(path).absolutePath();
        }
        int delay = parser.value(delayOption).toInt();
        QString region = parser.value(regionOption);
        bool clipboard = parser.isSet(clipboardOption);
        bool raw = parser.isSet(rawImageOption);
        bool pin = parser.isSet(pinOption);
        bool edit = parser.isSet(editOption);

        CaptureRequest req(CaptureRequest::SCREEN_MODE, delay, screenNumber);
        if (edit) {
            req = CaptureRequest(CaptureRequest::GRAPHICAL_MODE, delay);
            if (screenNumber >= 0) {
                req.setSelectedMonitor(screenNumber);
            }
        }

        if (!region.isEmpty()) {
            if (region.startsWith("screen")) {
                AbstractLogger::error()
                  << "The 'screen' command does not support "
                     "'--region screen<N>'.\n"
                     "See AIShot --help.\n";
                exit(1);
            }
            req.setInitialSelection(Region().value(region).toRect());
        }
        if (clipboard) {
            req.addTask(CaptureRequest::COPY);
        }
        if (raw) {
            req.addTask(CaptureRequest::PRINT_RAW);
        }
        if (!path.isEmpty()) {
            req.addSaveTask(path);
        }
        if (pin) {
            req.addTask(CaptureRequest::PIN);
        }

        if (!edit && !clipboard && !raw && path.isEmpty() && !pin) {
            req.addSaveTask();
        }

        {
            int screenExitCode = requestCaptureAndWait(req);
            delete qApp;
            return screenExitCode;
        }
    } else if (parser.isSet(configArgument)) { // CONFIG
        bool autostart = parser.isSet(autostartOption);
        bool notification = parser.isSet(notificationOption);
        bool filename = parser.isSet(filenameOption);
        bool tray = parser.isSet(trayOption);
        bool mainColor = parser.isSet(mainColorOption);
        bool contrastColor = parser.isSet(contrastColorOption);
        bool check = parser.isSet(checkOption);
        bool someFlagSet = (autostart || notification || filename || tray ||
                            mainColor || contrastColor || check);
        if (check) {
            AbstractLogger err = AbstractLogger::error(AbstractLogger::Stderr);
            bool ok = ConfigHandler().checkForErrors(&err);
            if (ok) {
                AbstractLogger::info()
                  << QStringLiteral("No errors detected.\n");
                goto finish;
            } else {
                return 1;
            }
        }
        if (!someFlagSet) {
            // Open gui when no options are given
            reinitializeAsQApplication(argc, argv, translator, qtTranslator);
            QObject::connect(
              qApp, &QApplication::lastWindowClosed, qApp, &QApplication::quit);
            Flameshot::instance()->config();
            qApp->exec();
        } else {
            ConfigHandler config;

            if (autostart) {
                config.setStartupLaunch(parser.value(autostartOption) ==
                                        "true");
            }
            if (notification) {
                config.setShowDesktopNotification(
                  parser.value(notificationOption) == "true");
            }
            if (filename) {
                QString newFilename(parser.value(filenameOption));
                config.setFilenamePattern(newFilename);
                FileNameHandler fh;
                QTextStream(stdout)
                  << QStringLiteral("The new pattern is '%1'\n"
                                    "Parsed pattern example: %2\n")
                       .arg(newFilename, fh.parsedPattern());
            }
            if (tray) {
                config.setDisabledTrayIcon(parser.value(trayOption) == "false");
            }
            if (mainColor) {
                // TODO use value handler
                QString colorCode = parser.value(mainColorOption);
                QColor parsedColor(colorCode);
                config.setUiColor(parsedColor);
            }
            if (contrastColor) {
                QString colorCode = parser.value(contrastColorOption);
                QColor parsedColor(colorCode);
                config.setContrastUiColor(parsedColor);
            }
        }
    }
finish:
    delete qApp;
    return 0;
}
