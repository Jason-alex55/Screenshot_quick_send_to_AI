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
#include "scroll/scrolle2e.h"
#include "tools/scroll/scrolltool.h"
#include "widgets/capture/capturetoolbutton.h"
#include "scroll/scrollmatcher.h"
#include "scroll/scrollcapturer.h"
#include "scroll/scrolltheme.h"
#include "utils/uitheme.h"
#include "scroll/scrollwindow.h"
#include "scroll/scrollzoomview.h"
#include "translate/componentdownloadtest.h"
#include "translate/translatetest.h"
#include "translate/translateflowtest.h"
#include "translate/translateservice.h"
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
#include <QImage>
#include <QLabel>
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
    if (gui) {
        UiTheme::instance();
    }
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

// ---------------------------------------------------------------------------
// Ground truth for the pinned picture: what is actually on screen.
//
// The previous check only compared window geometry, which is exactly how a
// wrong picture passed as "OK": the window was the right size, the pixels
// inside it were not. This grabs the window's pixels with GDI (physical
// coordinates - the process is per-monitor DPI aware, so GetWindowRect already
// speaks them) and looks for the test picture's own markers.
// ---------------------------------------------------------------------------
#ifdef Q_OS_WIN
static QImage grabDesktopRect(const QRect& rect)
{
    if (rect.width() <= 0 || rect.height() <= 0) {
        return QImage();
    }
    HDC screenDc = ::GetDC(nullptr);
    if (screenDc == nullptr) {
        return QImage();
    }
    HDC memoryDc = ::CreateCompatibleDC(screenDc);
    HBITMAP bitmap =
      ::CreateCompatibleBitmap(screenDc, rect.width(), rect.height());
    QImage image;
    if (memoryDc != nullptr && bitmap != nullptr) {
        HGDIOBJ previous = ::SelectObject(memoryDc, bitmap);
        ::BitBlt(memoryDc,
                 0,
                 0,
                 rect.width(),
                 rect.height(),
                 screenDc,
                 rect.left(),
                 rect.top(),
                 SRCCOPY | CAPTUREBLT);
        image = QImage(rect.width(), rect.height(), QImage::Format_RGB32);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = rect.width();
        info.bmiHeader.biHeight = -rect.height(); // top-down rows
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        if (::GetDIBits(memoryDc,
                        bitmap,
                        0,
                        rect.height(),
                        image.bits(),
                        &info,
                        DIB_RGB_COLORS) == 0) {
            image = QImage();
        }
        ::SelectObject(memoryDc, previous);
    }
    if (bitmap != nullptr) {
        ::DeleteObject(bitmap);
    }
    if (memoryDc != nullptr) {
        ::DeleteDC(memoryDc);
    }
    ::ReleaseDC(nullptr, screenDc);
    return image;
}
#endif

// The test picture is a solid blue frame with a red square in each corner: a
// clipped or wrongly scaled copy shows up immediately, because one of the four
// markers is missing or sits outside the rectangle the box promises.
static inline bool isMarkerRed(QRgb c)
{
    return qRed(c) > 140 && qGreen(c) < 100 && qBlue(c) < 100;
}

static inline bool isPictureBlue(QRgb c)
{
    // The test picture's exact fill (38, 92, 160). A loose "anything bluish"
    // test also matches the desktop wallpaper and the taskbar, which are
    // visible through the window's translucent padding.
    return qAbs(qRed(c) - 38) < 16 && qAbs(qGreen(c) - 92) < 16 &&
           qAbs(qBlue(c) - 160) < 16;
}

// Compact x,y WxH formatting for the report lines.
static QString rectText(const QRect& rect)
{
    return QStringLiteral("%1,%2 %3x%4")
      .arg(rect.x())
      .arg(rect.y())
      .arg(rect.width())
      .arg(rect.height());
}

struct ScreenContent
{
    // Bounding box of the four red corner markers. Their positions are fixed in
    // the picture, so this box is a scale measurement: the desktop visible
    // through the window's translucent padding can be any colour, but it cannot
    // produce this box.
    QRect markerBox;
    int redQuadrants{ 0 }; // which quadrants of the expected rect hold a marker
    int redOutside{ 0 };   // marker pixels outside the expected rect
    qreal blueFill{ 0.0 }; // share of the expected rect covered by picture blue
};

static ScreenContent analyseOnScreen(const QImage& image, const QRect& expected)
{
    ScreenContent result;
    if (image.isNull() || expected.isEmpty()) {
        return result;
    }
    const QRect bounds = expected.adjusted(-2, -2, 2, 2);
    // Everything is measured strictly inside the promised rectangle. The
    // window's padding band is translucent, so it shows the desktop, and an
    // app with a red toolbar a few pixels above the picture produced a fake
    // "marker" there. Markers belong inside the picture by construction; a copy
    // drawn too large puts them outside and then they are simply not found,
    // which is what the quadrant check reports.
    QRect markers;
    int blueInside = 0;
    int blueTotal = 0;
    for (int y = qMax(0, expected.top()); y <= qMin(image.height() - 1, expected.bottom()); ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = qMax(0, expected.left()); x <= qMin(image.width() - 1, expected.right()); ++x) {
            ++blueTotal;
            if (isPictureBlue(row[x])) {
                ++blueInside;
            }
        }
    }
    const int top = qMax(0, expected.top());
    const int bottom = qMin(image.height() - 1, expected.bottom());
    const int left = qMax(0, expected.left());
    const int right = qMin(image.width() - 1, expected.right());
    for (int y = top; y <= bottom; ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = left; x <= right; ++x) {
            const QRgb pixel = row[x];
            if (!isMarkerRed(pixel)) {
                continue;
            }
            const QRect at(x, y, 1, 1);
            markers = markers.isNull() ? at : markers.united(at);
            Q_UNUSED(bounds)
            const int quadrant = (y >= expected.center().y() ? 2 : 0) |
                                 (x >= expected.center().x() ? 1 : 0);
            result.redQuadrants |= 1 << quadrant;
        }
    }
    result.markerBox = markers;
    result.blueFill = blueTotal > 0 ? qreal(blueInside) / blueTotal : 0.0;
    return result;
}

int main(int argc, char* argv[]);

namespace {

// Checks the parts of the feature that need a screen but no user: the toolbar
// entry, its icon, and that a legacy profile still ends up showing the button.
// Run with: AIShot.exe --scroll-ui-test
static int runScrollUiTest()
{
    QStringList lines;
    int failures = 0;
    auto check = [&](const QString& name, bool ok, const QString& detail) {
        if (!ok) {
            ++failures;
        }
        lines << QStringLiteral("%1 %2 : %3")
                   .arg(ok ? QStringLiteral("OK  ") : QStringLiteral("FAIL"),
                        name,
                        detail);
    };

    const QVector<CaptureTool::Type> iterable =
      CaptureToolButton::getIterableButtonTypes().toVector();
    check(QStringLiteral("type is registered in the tool table"),
          iterable.contains(CaptureTool::TYPE_SCROLL),
          QStringLiteral("%1 entries").arg(iterable.size()));

    // A brand-new profile gets ButtonList::fallback(); an existing one gets the
    // insertion rule below.
    ButtonList buttonList;
    const QList<CaptureTool::Type> defaults =
      buttonList.fallback().value<QList<CaptureTool::Type>>();
    check(QStringLiteral("type is in the default toolbar"),
          defaults.contains(CaptureTool::TYPE_SCROLL),
          QStringLiteral("%1 entries").arg(defaults.size()));

    // What the overlay sees is the *stored* profile list, which for an existing
    // install predates this tool: the insertion rule is the thing under test.
    QVector<CaptureTool::Type> legacy;
    legacy << CaptureTool::TYPE_PIN << CaptureTool::TYPE_HANGROPE
           << CaptureTool::TYPE_ACCEPT << CaptureTool::TYPE_EXIT;
    scroll::ensureToolbarEntry(&legacy);
    const int at = legacy.indexOf(CaptureTool::TYPE_SCROLL);
    check(QStringLiteral("legacy profile gains the button after the rope"),
          at >= 0 && legacy.at(at - 1) == CaptureTool::TYPE_HANGROPE,
          QStringLiteral("index %1 of %2").arg(at).arg(legacy.size()));

    QVector<CaptureTool::Type> withoutRope;
    withoutRope << CaptureTool::TYPE_PIN << CaptureTool::TYPE_ACCEPT;
    scroll::ensureToolbarEntry(&withoutRope);
    const int beforeAccept = withoutRope.indexOf(CaptureTool::TYPE_ACCEPT);
    check(QStringLiteral("… or before accept when there is no rope"),
          withoutRope.indexOf(CaptureTool::TYPE_SCROLL) == beforeAccept - 1,
          QStringLiteral("order %1").arg(withoutRope.size()));

    QVector<CaptureTool::Type> already;
    already << CaptureTool::TYPE_SCROLL << CaptureTool::TYPE_PIN;
    scroll::ensureToolbarEntry(&already);
    check(QStringLiteral("… and never twice"),
          already.count(CaptureTool::TYPE_SCROLL) == 1 &&
            already.first() == CaptureTool::TYPE_SCROLL,
          QStringLiteral("%1 entries").arg(already.size()));

    // The button itself: does it build, does it have an icon and a tooltip that
    // reads like something a person would click.
    CaptureToolButton button(CaptureTool::TYPE_SCROLL);
    button.show();
    QApplication::processEvents();
    const QPixmap shot = button.grab();
    const QString file =
      QDir::tempPath() + QStringLiteral("/aishot-scroll-button.png");
    shot.save(file);
    // The icon is what the user clicks: it has to come from the packaged
    // resource, not from a missing-file placeholder.
    const QIcon icon = button.icon();
    const QImage iconImage = icon.pixmap(24, 24).toImage();
    int drawn = 0;
    for (int y = 0; y < iconImage.height(); ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(iconImage.constScanLine(y));
        for (int x = 0; x < iconImage.width(); ++x) {
            if (qAlpha(row[x]) > 8) {
                ++drawn;
            }
        }
    }
    // A missing resource gives a null icon and QIcon::pixmap returns an empty
    // image, so "something was actually drawn" is the meaningful test. The glyph
    // itself is white on transparent, which is why comparing channels would not
    // work here.
    check(QStringLiteral("button renders its icon"),
          !icon.isNull() && !iconImage.isNull() && drawn > 40,
          QStringLiteral("%1x%2 button, icon %3x%4 with %5 painted pixels, "
                         "saved to %6")
            .arg(shot.width())
            .arg(shot.height())
            .arg(iconImage.width())
            .arg(iconImage.height())
            .arg(drawn)
            .arg(file));
    CaptureTool* tool = button.tool();
    check(QStringLiteral("button owns a live scroll tool"),
          tool != nullptr && tool->type() == CaptureTool::TYPE_SCROLL &&
            !tool->name().isEmpty() && !tool->description().isEmpty(),
          tool != nullptr
            ? QStringLiteral("%1 / %2").arg(tool->name(), tool->description())
            : QStringLiteral("no tool"));

    // The finished-capture window: it has to be readable, which for a 600 x 12,000
    // picture means zoom and pan, not one scaled pixmap. These run on an off-screen
    // widget - no screen, no mouse - because everything the view does is arithmetic on
    // the visible rectangle.
    {
        QImage tall(600, 6000, QImage::Format_RGB32);
        tall.fill(Qt::white);
        scroll::ZoomView view;
        view.resize(400, 300);
        view.setImage(tall);
        const qreal fit = view.zoom();
        const QRectF fitted = view.visibleImageRect();
        check(QStringLiteral("result view fits the whole capture"),
              view.fitted() && fitted.height() >= 5990 && fit < 0.06,
              QStringLiteral("zoom %1, visible %2 x %3 of %4 x %5 at 400x300")
                .arg(fit, 0, 'f', 4)
                .arg(qRound(fitted.width()))
                .arg(qRound(fitted.height()))
                .arg(tall.width())
                .arg(tall.height()));

        // Zooming must keep the pixel under the anchor: the middle one, here.
        const QPointF centreBefore = view.visibleImageRect().center();
        view.zoomBy(3.0);
        const QPointF centreAfter = view.visibleImageRect().center();
        const QRectF zoomed = view.visibleImageRect();
        check(QStringLiteral("zoom keeps the centre on the same pixel"),
              !view.fitted() && qAbs(centreBefore.y() - centreAfter.y()) < 8 &&
                zoomed.height() < 2100,
              QStringLiteral("centre %1 -> %2, visible height %3")
                .arg(qRound(centreBefore.y()))
                .arg(qRound(centreAfter.y()))
                .arg(qRound(zoomed.height())));

        // Panning is clamped: a 20,000 pixel drag must not leave the window looking at
        // background.
        view.panBy(QPointF(0, 20000));
        const QRectF panned = view.visibleImageRect();
        check(QStringLiteral("dragging cannot push the picture out of view"),
              panned.bottom() <= tall.height() + 1 && panned.top() >= -1 &&
                panned.height() < 2100,
              QStringLiteral("visible rows %1..%2 of %3")
                .arg(qRound(panned.top()))
                .arg(qRound(panned.bottom()))
                .arg(tall.height()));

        view.showBadge(QStringLiteral("已复制到剪贴板"), 5000);
        auto* badge = view.findChild<QLabel*>(QStringLiteral("scrollBadge"));
        check(QStringLiteral("copying is confirmed on screen"),
              badge != nullptr && badge->isVisibleTo(&view) && !badge->text().isEmpty(),
              badge != nullptr ? badge->text() : QStringLiteral("no badge"));
    }

    // The preview: the shape of the capture, not a crop of its last screenful.
    {
        const QSize box(228, 288);
        const QSize shot = scroll::fittedSize(QSize(600, 300), box);
        const QSize longShot = scroll::fittedSize(QSize(600, 12000), box);
        check(QStringLiteral("preview of a short capture keeps the box width"),
              shot == QSize(228, 114),
              QStringLiteral("%1x%2").arg(shot.width()).arg(shot.height()));
        check(QStringLiteral("preview of a long capture becomes a thin strip"),
              longShot.height() == box.height() && longShot.width() < 20,
              QStringLiteral("%1x%2 (box %3x%4)")
                .arg(longShot.width())
                .arg(longShot.height())
                .arg(box.width())
                .arg(box.height()));
    }

    // Both windows, rendered to files: the only way to see that the theme actually
    // reached them (the colours come from the user's settings, not from this file).
    {
        scroll::CaptureRegion region;
        region.logical = QRect(120, 120, 420, 300);
        region.physical = region.logical;
        region.dpr = 1.0;
        scroll::ScrollWindow bar(region);
        QImage content(420, 5200, QImage::Format_RGB32);
        content.fill(QColor(250, 250, 252));
        {
            QPainter painter(&content);
            painter.setPen(QColor(40, 44, 52));
            for (int y = 20; y < content.height(); y += 46) {
                painter.drawText(QRect(16, y, 380, 24), Qt::AlignLeft,
                                 QStringLiteral("line %1 — the page being captured")
                                   .arg(y / 46));
            }
        }
        QImage topBar(420, 40, QImage::Format_RGB32);
        topBar.fill(QColor(0, 127, 224));
        QImage bottomBar(420, 48, QImage::Format_RGB32);
        bottomBar.fill(QColor(220, 40, 40));
        bar.setPreview(content, content.height(), topBar, bottomBar);
        bar.show();
        QApplication::processEvents();
        const QPixmap barShot = bar.grab();
        const QString barFile =
          QDir::tempPath() + QStringLiteral("/aishot-scroll-bar.png");
        barShot.save(barFile);
        auto* preview = bar.findChild<QLabel*>(QStringLiteral("scrollPreviewFrame"));
        check(QStringLiteral("control bar renders with the configured theme"),
              !barShot.isNull() && preview != nullptr &&
                barShot.width() ==
                  qRound(bar.width() * bar.devicePixelRatioF()),
              QStringLiteral("%1x%2, preview box %3x%4, saved to %5")
                .arg(barShot.width())
                .arg(barShot.height())
                .arg(preview != nullptr ? preview->width() : -1)
                .arg(preview != nullptr ? preview->height() : -1)
                .arg(barFile));
        auto* thumb = bar.findChild<QLabel*>(QStringLiteral("scrollPreview"));
        const QImage thumbImage = thumb != nullptr ? thumb->pixmap().toImage() : QImage();
        const QColor topPixel = !thumbImage.isNull()
                                  ? thumbImage.pixelColor(thumbImage.width() / 2, 0)
                                  : QColor();
        const QColor bottomPixel =
          !thumbImage.isNull()
            ? thumbImage.pixelColor(thumbImage.width() / 2, thumbImage.height() - 1)
            : QColor();
        check(QStringLiteral("preview includes the fixed top and bottom bars once"),
              !thumbImage.isNull() &&
                qAbs(topPixel.red() - 0) <= 8 && qAbs(topPixel.green() - 127) <= 8 &&
                qAbs(topPixel.blue() - 224) <= 8 &&
                qAbs(bottomPixel.red() - 220) <= 8 &&
                qAbs(bottomPixel.green() - 40) <= 8 &&
                qAbs(bottomPixel.blue() - 40) <= 8,
              QStringLiteral("thumb %1x%2 top=%3 bottom=%4")
                .arg(thumbImage.width()).arg(thumbImage.height())
                .arg(topPixel.name(), bottomPixel.name()));
        bar.close();

        QImage result(596, 2600, QImage::Format_RGB32);
        result.fill(Qt::white);
        {
            QPainter painter(&result);
            painter.fillRect(QRect(0, 0, 596, 64), QColor(0, 127, 224));
            painter.fillRect(QRect(0, 2536, 596, 64), QColor(0, 127, 224));
            painter.setPen(QColor(30, 34, 40));
            for (int y = 90; y < 2500; y += 40) {
                painter.drawText(QRect(20, y, 540, 20), Qt::AlignLeft,
                                 QStringLiteral("content row %1").arg(y));
            }
        }
        scroll::showScrollResult(result);
        QApplication::processEvents();
        QWidget* shown = nullptr;
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            if (widget->windowTitle() == QStringLiteral("长截图结果")) {
                shown = widget;
            }
        }
        const QString resultFile =
          QDir::tempPath() + QStringLiteral("/aishot-scroll-result.png");
        QString detail = QStringLiteral("no window");
        bool ok = false;
        if (shown != nullptr) {
            QApplication::processEvents();
            const QPixmap shot = shown->grab();
            shot.save(resultFile);
            auto* view = shown->findChild<scroll::ZoomView*>();
            ok = !shot.isNull() && view != nullptr && view->hasImage() &&
                 view->imageSize() == result.size();
            detail = QStringLiteral("%1x%2 window, view %3x%4, image %5x%6, "
                                    "saved to %7")
                       .arg(shot.width())
                       .arg(shot.height())
                       .arg(view != nullptr ? view->width() : -1)
                       .arg(view != nullptr ? view->height() : -1)
                       .arg(view != nullptr ? view->imageSize().width() : -1)
                       .arg(view != nullptr ? view->imageSize().height() : -1)
                       .arg(resultFile);
            shown->close();
        }
        check(QStringLiteral("result window shows the full-resolution picture"), ok,
              detail);
    }

    const QString text = lines.join(QLatin1Char('\n'));
    qInfo().noquote() << text;
    QFile out(QDir::tempPath() + QStringLiteral("/aishot-scroll-ui-test.txt"));
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        out.write(text.toUtf8());
        out.close();
    }
    return failures;
}

} // namespace

namespace {

// Deterministic sample set for the scroll-capture matcher. Runs without a
// desktop: synthetic pages with known offsets, a periodic texture, a frozen
// frame, a step larger than the overlap, unrelated frames and a reverse scroll.
// Run with: AIShot.exe --scroll-test  (report: %TEMP%\aishot-scroll-test.txt)
static int runScrollTest()
{
    QStringList report;
    const int failures = scroll::scrollMatcherSelfTest(&report);
    const QString text = report.join(QLatin1Char('\n'));
    qInfo().noquote() << QStringLiteral("scroll-test://n") + text;
    QFile out(QDir::tempPath() + QStringLiteral("/aishot-scroll-test.txt"));
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        out.write(text.toUtf8());
        out.close();
    }
    return failures == 0 ? 0 : 1;
}

} // namespace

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

    // Two construction paths, because they hand the window different things and
    // only one of them was healthy:
    //
    //   rope    - a picture loaded from the shot store: DPR 1, logical geometry.
    //   capture - what the capture overlay pins: a pixmap carrying the *device*
    //             pixel ratio of the monitor it was grabbed on, and the selection
    //             rect in device pixels.
    //
    // Same logical picture (900x600) either way, so any difference in behaviour
    // is the construction, not the content.
    //   ghost   - a fresh capture (device-pixel ratio + device-pixel rect) with
    //             the rope enabled, i.e. fromRope = false: dragging then moves a
    //             ghost card and the window itself only jumps at the release.
    //             That is the path the toolbar's pin button produces, and the one
    //             a rope-opened window (fromRope = true) never takes.
    const QString scenario =
      QString::fromLatin1(qgetenv("AISHOT_PIN_TEST_SCENARIO")).toLower();
    const bool ghostScenario = scenario == QLatin1String("ghost");
    const bool captureScenario = scenario == QLatin1String("capture") ||
                                 ghostScenario;
    const QSize picturePixels = captureScenario ? QSize(1800, 1200)
                                                : QSize(900, 600);

    QPixmap shot(picturePixels);
    shot.fill(QColor(38, 92, 160));
    {
        // Markers in fractions of the picture, so the same picture can serve
        // both pixel densities and the promise can be recomputed from whatever
        // rectangle is actually painted.
        const int marker = qRound(shot.width() * 0.055);
        const int pad = qRound(shot.width() * 0.012);
        QPainter painter(&shot);
        painter.setPen(Qt::white);
        const QRect frame = shot.rect().adjusted(0, 0, -1, -1);
        painter.drawRect(frame);
        painter.drawRect(frame.adjusted(3, 3, -3, -3));
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(200, 30, 30));
        painter.drawRect(QRect(pad, pad, marker, marker));
        painter.drawRect(
          QRect(shot.width() - pad - marker, pad, marker, marker));
        painter.drawRect(
          QRect(pad, shot.height() - pad - marker, marker, marker));
        painter.drawRect(QRect(shot.width() - pad - marker,
                               shot.height() - pad - marker,
                               marker,
                               marker));
        painter.setPen(Qt::white);
        painter.drawText(shot.rect(), Qt::AlignCenter,
                         QStringLiteral("AIShot DPI test"));
        painter.end();
    }
    if (captureScenario) {
        shot.setDevicePixelRatio(2.0);
    }
    const QRect pinGeometry =
      captureScenario
        ? QRect(400, 240, picturePixels.width(), picturePixels.height())
        : QRect(0, 0, picturePixels.width(), picturePixels.height());

    // fromRope = true: the rope drop path moves a ghost card instead of the
    // window, which would test the rope, not the monitor crossing.
    auto* pin = new PinWidget(shot, pinGeometry, !ghostScenario);
    pin->show();
    // Fully inside the monitor: the constructor leaves the window where the
    // selection was, which can hang over the screen edge, and a partly off-screen
    // window cannot have its pixels judged.
    pin->move(QPoint(40, 40));

    QList<QPointF> centers;
    for (QScreen* screen : screens) {
        centers << QPointF(screen->availableGeometry().center());
    }

    int failures = 0;
    QStringList log;
    QSize baseline = pin->size();

    // `local` matters: which part of the window was grabbed decides whether the
    // press starts a move or an edge resize, and the handlers look at exactly
    // that point.
    auto sendPressAt = [pin](const QPointF& local, const QPointF& global) {
        QMouseEvent event(QEvent::MouseButtonPress,
                          local,
                          global,
                          Qt::LeftButton,
                          Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(pin, &event);
    };
    auto sendPress = [sendPressAt,
                      pin](const QPointF& global) {
        sendPressAt(QPointF(pin->rect().center()), global);
    };
    auto sendMoveAt = [pin](const QPointF& local, const QPointF& global) {
        QMouseEvent event(QEvent::MouseMove,
                          local,
                          global,
                          Qt::NoButton,
                          Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(pin, &event);
    };
    auto sendReleaseAt = [pin](const QPointF& local, const QPointF& global) {
        QMouseEvent event(QEvent::MouseButtonRelease,
                          local,
                          global,
                          Qt::LeftButton,
                          Qt::NoButton,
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
    // `target`. One move per event-loop turn, with a pause between them: a real
    // pointer delivers WM_DPICHANGED, the resize it triggers and a repaint
    // *between* two mouse moves. Firing them back to back in one turn hides the
    // whole crossing from Qt and made the earlier version of this test pass on
    // code that was visibly broken.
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
            QEventLoop turn;
            QTimer::singleShot(8, &turn, &QEventLoop::quit);
            turn.exec();
        }
        sendRelease(target);
        QEventLoop settle;
        QTimer::singleShot(40, &settle, &QEventLoop::quit);
        settle.exec();
    };
    // The rectangle the label claims for the picture, in window-local logical
    // pixels: the label's box with the picture centred inside it.
    auto expectedPicture = [pin]() -> QRectF {
        QLabel* label = pin->findChild<QLabel*>();
        if (label == nullptr) {
            return QRectF();
        }
        const QRect box = label->geometry();
        const QPixmap pixmap = label->pixmap(Qt::ReturnByValue);
        const QSizeF picture = pixmap.deviceIndependentSize();
        return QRectF(
          QPointF(box.x() + (box.width() - picture.width()) / 2.0,
                  box.y() + (box.height() - picture.height()) / 2.0),
          picture);
    };
    auto savedGrabs = std::make_shared<int>(0);
    auto check = [&](const QString& tag) {
        QLabel* label = pin->findChild<QLabel*>();
        QScreen* screen = pin->windowHandle() != nullptr
                            ? pin->windowHandle()->screen()
                            : nullptr;
        const qreal dpr = screen != nullptr ? screen->devicePixelRatio() : 0.0;
        const QSize now = pin->size();
        const bool sizeOk = now == baseline;
        // A label clamped by the layout to the pixmap's own hint sticks out of
        // the window, and the picture is then painted clipped.
        const bool labelFits =
          label != nullptr && pin->rect().contains(label->geometry());
        // The rasterised copy must be made for this monitor. A stale ratio here
        // means the picture keeps the density of the screen it came from while
        // the surface already has the new one.
        const qreal pmDpr = label != nullptr
                              ? label->pixmap(Qt::ReturnByValue)
                                  .devicePixelRatio()
                              : 0.0;
        const bool renderDprOk = label != nullptr && qFuzzyCompare(pmDpr, dpr);
        // The contract is "same logical size, physical pixels follow the DPI".
        // Checked against the native window, because that is the surface the
        // user sees; a mismatch here would mean the window is drawn at one
        // density while occupying another.
        int physW = 0;
        int physH = 0;
        QRect windowPhysical;
#ifdef Q_OS_WIN
        if (HWND handle = reinterpret_cast<HWND>(pin->winId())) {
            RECT rect{};
            if (GetWindowRect(handle, &rect)) {
                physW = rect.right - rect.left;
                physH = rect.bottom - rect.top;
                windowPhysical = QRect(rect.left, rect.top, physW, physH);
            }
        }
#endif
        const bool physOk =
          physW == 0 ||
          (qAbs(physW - qRound(now.width() * dpr)) <= 1 &&
           qAbs(physH - qRound(now.height() * dpr)) <= 1);

        // Pixels: the only evidence that answers "did the user see the whole
        // picture". Expected rect converted with the monitor's density, because
        // the grab speaks physical pixels.
        const QRectF wanted = expectedPicture();
        const QRect wantedPhysical(qRound(wanted.x() * dpr),
                                   qRound(wanted.y() * dpr),
                                   qRound(wanted.width() * dpr),
                                   qRound(wanted.height() * dpr));
        QImage grab;
        ScreenContent content;
        QString contentNote = QStringLiteral("no-grab");
        bool contentOk = true;
#ifdef Q_OS_WIN
        // A window straddling two monitors is partly drawn by the other
        // monitor's surface (Windows scales that part), so its pixels are not
        // evidence about this window's own drawing. Geometry is still checked.
        const bool singleMonitor =
          screen != nullptr && screen->geometry().contains(pin->frameGeometry());
        if (!windowPhysical.isEmpty() && singleMonitor) {
            grab = grabDesktopRect(windowPhysical);
            content = analyseOnScreen(grab, wantedPhysical);
            // Where the four markers have to be for the picture to be drawn
            // whole and at the promised size: the source ones sit 10px inside
            // its edge, so their box spans the picture minus 20px a side, scaled
            // by however large the picture ends up being drawn.
            // The marker pad is a fraction of the picture's *width* in source
            // pixels, so in drawn pixels it is the same number on both axes
            // (the picture is scaled uniformly).
            const int pad = qRound(wantedPhysical.width() * 0.012);
            const QRect promisedMarkers = wantedPhysical.adjusted(pad, pad, -pad, -pad);
            const int tolX = qMax(8, qRound(promisedMarkers.width() * 0.02));
            const int tolY = qMax(8, qRound(promisedMarkers.height() * 0.02));
            const QRect seen = content.markerBox;
            // Scale and placement: a copy drawn at half size, at twice the size,
            // or clipped to a corner all move this box by far more than 2%.
            const bool scaleOk =
              seen.isValid() &&
              qAbs(seen.left() - promisedMarkers.left()) <= tolX &&
              qAbs(seen.right() - promisedMarkers.right()) <= tolX &&
              qAbs(seen.top() - promisedMarkers.top()) <= tolY &&
              qAbs(seen.bottom() - promisedMarkers.bottom()) <= tolY;
            // The promised rectangle really is picture, not letterbox band or
            // desktop shining through.
            const bool fillOk = content.blueFill > 0.6;
            // All four markers inside it: the picture is whole, not a crop.
            const bool markersOk = content.redQuadrants == 0xF;
            contentOk = scaleOk && fillOk && markersOk;
            contentNote = QStringLiteral("markers=%1 want=%2 fill=%3 quad=%4")
                            .arg(rectText(seen), rectText(promisedMarkers))
                            .arg(content.blueFill, 0, 'f', 2)
                            .arg(content.redQuadrants);
            // With tracing on, keep every capture: the report says the numbers
            // are right, and the PNGs let a human check the same states.
            if (!grab.isNull() && qEnvironmentVariableIsSet("AISHOT_PIN_TRACE")) {
                grab.save(QDir::tempPath() +
                          QStringLiteral("/aishot-pin-shot-%1.png")
                            .arg(++(*savedGrabs), 2, 10, QLatin1Char('0')));
            }
            if (!contentOk && !grab.isNull()) {
                const QString file =
                  QDir::tempPath() +
                  QStringLiteral("/aishot-pin-fail-%1.png").arg(++(*savedGrabs));
                grab.save(file);
                contentNote += QStringLiteral(" saved=%1").arg(file);
            }
        } else if (!singleMonitor) {
            contentNote = QStringLiteral("straddling, pixels not judged");
        }
#endif

        const bool allOk =
          sizeOk && labelFits && renderDprOk && physOk && contentOk;
        if (!allOk) {
            ++failures;
        }
        log << QStringLiteral(
                 "%1 size=%2x%3 want=%4x%5 physical=%6x%7 dpr=%8 pmDpr=%9 "
                 "labelFits=%10 %11 screen=%12 %13")
                 .arg(tag)
                 .arg(now.width())
                 .arg(now.height())
                 .arg(baseline.width())
                 .arg(baseline.height())
                 .arg(physW)
                 .arg(physH)
                 .arg(dpr, 0, 'f', 2)
                 .arg(pmDpr, 0, 'f', 2)
                 .arg(labelFits ? 1 : 0)
                 .arg(contentNote)
                 .arg(screen != nullptr ? screen->name()
                                        : QStringLiteral("?"))
                 .arg(allOk ? QStringLiteral("OK") : QStringLiteral("FAIL"));
    };

    QEventLoop loop;
    auto finish = [&]() {
        const QString report =
          QStringLiteral("scenario=%1 picture=%2x%3 pixmapDpr=%4\n")
            .arg(ghostScenario ? QStringLiteral("ghost")
                               : captureScenario ? QStringLiteral("capture")
                                                 : QStringLiteral("rope"))
            .arg(picturePixels.width())
            .arg(picturePixels.height())
            .arg(shot.devicePixelRatio(), 0, 'f', 2) +
          log.join(QLatin1Char('\n'));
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

                // Edge resize: grab the right border (not the body - a press on
                // the body moves the window) and pull it 80px.
                const QPointF grabLocal(pin->width() - 2, pin->height() / 2.0);
                const QPointF grabGlobal =
                  QPointF(pin->frameGeometry().topLeft()) + grabLocal;
                const QSize beforeResize = pin->size();
                sendPressAt(grabLocal, grabGlobal);
                sendMoveAt(grabLocal + QPointF(80, 0), grabGlobal + QPointF(80, 0));
                sendReleaseAt(grabLocal + QPointF(80, 0),
                              grabGlobal + QPointF(80, 0));
                const QSize afterResize = pin->size();
                if (afterResize.width() <= beforeResize.width()) {
                    // The grab missed the border band: that would silently turn
                    // this check into a second move test.
                    log << QStringLiteral(
                             "edge resize did not change the width: %1x%2 -> "
                             "%3x%4")
                             .arg(beforeResize.width())
                             .arg(beforeResize.height())
                             .arg(afterResize.width())
                             .arg(afterResize.height());
                    ++failures;
                }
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

    QTimer::singleShot(600, [&, step]() {
        // The state before any gesture: if this one is already wrong, the
        // starting point is the problem, not the crossing.
        check(QStringLiteral("initial"));
        (*step)();
    });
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
    // AISHOT_AI_INJECT_DIAG=1 sends one test screenshot to the default
    // provider (local test pages / custom-site injection diagnostics).
    const bool aiInjectDiag =
      aiWebArg && qEnvironmentVariableIsSet("AISHOT_AI_INJECT_DIAG");
    const bool aiWeb =
      aiWebArg &&
      (aiSmoke || escDiag || browseDiag || aiPinDiag || aiInjectDiag ||
       qEnvironmentVariableIsSet("AISHOT_AI_WEB_DIAG"));
    // Automated monitor-crossing check for the pinned window (see
    // runPinDpiTest above). Kept out of the normal switches on purpose.
    const bool pinDpiTestArg =
      argc == 2 &&
      QString::fromLocal8Bit(argv[1]) == QStringLiteral("--pin-dpi-test");
    // Automated sample test for the scroll-capture matcher (see runScrollTest).
    const bool scrollTestArg =
      argc == 2 &&
      QString::fromLocal8Bit(argv[1]) == QStringLiteral("--scroll-test");
    // End-to-end scroll capture on the real desktop with a self-built target.
    const bool scrollE2eArg =
      argc == 2 &&
      QString::fromLocal8Bit(argv[1]) == QStringLiteral("--scroll-e2e-test");
    // Toolbar/entry check for scroll capture: no capture overlay needed.
    const bool scrollUiArg =
      argc == 2 &&
      QString::fromLocal8Bit(argv[1]) == QStringLiteral("--scroll-ui-test");
    // Local OCR self test (synthetic pictures with known text, no desktop).
    const bool ocrTestArg =
      argc == 2 &&
      QString::fromLocal8Bit(argv[1]) == QStringLiteral("--ocr-test");
    const bool translateTestArg =
      argc == 2 &&
      QString::fromLocal8Bit(argv[1]) == QStringLiteral("--translate-test");
    const bool translateUiTestArg =
      argc == 2 &&
      QString::fromLocal8Bit(argv[1]) == QStringLiteral("--translate-ui-test");
    const bool translateE2eTestArg =
      argc == 2 &&
      QString::fromLocal8Bit(argv[1]) == QStringLiteral("--translate-e2e-test");
    const bool translateDownloadTestArg =
      argc == 2 &&
      QString::fromLocal8Bit(argv[1]) == QStringLiteral("--translate-download-test");

    // No arguments, or the explicit startup switch, launches the resident
    // process without opening a foreground window.
    if (argc == 1 || startInTray || aiWebArg || pinDpiTestArg || scrollTestArg ||
        scrollE2eArg || scrollUiArg || ocrTestArg || translateTestArg ||
        translateUiTestArg || translateE2eTestArg || translateDownloadTestArg) {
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

        if (scrollTestArg) {
            return runScrollTest();
        }

        if (scrollE2eArg) {
            return scroll::runScrollE2E();
        }

        if (scrollUiArg) {
            return runScrollUiTest();
        }

        if (ocrTestArg) {
            QStringList report;
            const int failures = translate::runOcrSelfTest(&report);
            const QString text = report.join(QLatin1Char('\n'));
            QFile out(QDir::tempPath() + QStringLiteral("/aishot-ocr-test.txt"));
            if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                out.write(text.toUtf8());
                out.close();
            }
            qInfo().noquote() << text;
            return failures == 0 ? 0 : 1;
        }
        if (translateTestArg) {
            QStringList report;
            const int failures = translate::runTranslateSelfTest(&report);
            const QString text = report.join(QLatin1Char('\n'));
            QFile out(QDir::tempPath() + QStringLiteral("/aishot-translate-test.txt"));
            if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                out.write(text.toUtf8());
                out.close();
            }
            qInfo().noquote() << text;
            return failures == 0 ? 0 : 1;
        }
        if (translateDownloadTestArg) {
            QStringList report;
            const int failures = translate::runTranslateDownloadTest(&report);
            const QString text = report.join(QLatin1Char('\n'));
            QFile out(QDir::tempPath() + QStringLiteral("/aishot-translate-download-test.txt"));
            if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                out.write(text.toUtf8());
                out.close();
            }
            qInfo().noquote() << text;
            return failures == 0 ? 0 : 3;
        }
        if (translateUiTestArg || translateE2eTestArg) {
            QStringList report;
            const int failures = translateUiTestArg
                                   ? translate::runTranslateUiTest(&report)
                                   : translate::runTranslateE2ETest(&report);
            const QString text = report.join(QLatin1Char('\n'));
            const QString file = translateUiTestArg
                                   ? QStringLiteral("/aishot-translate-ui-test.txt")
                                   : QStringLiteral("/aishot-translate-e2e-test.txt");
            QFile out(QDir::tempPath() + file);
            if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                out.write(text.toUtf8());
                out.close();
            }
            qInfo().noquote() << text;
            QCoreApplication::exit(failures == 0 ? 0 : 2);
            return failures == 0 ? 0 : 2;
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
        // Local OCR / translation warm-up. Both run on worker threads so the
        // tray icon and hotkey are already usable; they only happen when the
        // user enabled them, and long after the window is up.
        {
            ConfigHandler warmupConfig;
            if (warmupConfig.translatePreloadOcr()) {
                QTimer::singleShot(900, c, []() {
                    translate::TranslateService::instance()->preloadOcr();
                });
            }
            if (warmupConfig.translatePreloadModels()) {
                QString direction = warmupConfig.translateTargetDirection();
                if (direction.isEmpty() || direction == QStringLiteral("auto")) {
                    direction = QStringLiteral("zh-en");
                }
                QTimer::singleShot(1200, c, [direction]() {
                    translate::TranslateService::instance()->preloadTranslation(direction);
                });
            }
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
        if (aiInjectDiag) {
            // Give the default custom page time to load, then send one shot.
            QTimer::singleShot(5500, c, &Flameshot::runAiInjectDiagnostic);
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
