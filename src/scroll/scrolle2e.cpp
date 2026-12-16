// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "scrolle2e.h"

#include "ai/ailogging.h"
#include "scroll/scrollcapturer.h"
#include "scroll/scrollsession.h"
#include "scroll/scrolltheme.h"

#include <QApplication>
#include <QCursor>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QPair>
#include <QPaintEvent>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector>
#include <QWidget>

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif

#include <algorithm>

namespace scroll {

namespace {

// ---------------------------------------------------------------------------
// The fake page.
//
// Every band of kBandLogical logical pixels is filled with a colour that encodes
// its own index: index = (r << 16) | (g << 8) | b. Decoding a stitched picture
// therefore answers "which page rows, in which order" for every single row, which
// is the only way to prove that nothing was duplicated or dropped at a seam.
// ---------------------------------------------------------------------------
constexpr int kBandLogical = 6;
constexpr int kBarLogical = 48;
constexpr int kTextEveryBands = 5;

// The index lives in green/blue; red carries a per-band watermark luminance.
//
// The watermark exists because the matcher works on a *grey* signature: bands that
// differ only in hue are, to it, one featureless surface. Two earlier versions of
// this palette taught that the hard way - one alternating red on band parity, which
// made a two-band shift indistinguishable, and one cycling through 64 levels, which
// still let a fixed bar outvote the real offset. The watermark is a hash of the
// index, so any wrong offset disagrees on most rows and the real offset wins on
// evidence. This is a test fixture, not a model of a real page: realistic content
// (text, images, ragged paragraphs) is what the matcher's own sample page covers.
QColor bandColor(int index)
{
    const quint32 mixed = (quint32(index) * 2654435761u) ^ 0x9E3779B9u;
    return QColor(8 + int((mixed >> 24) % 90) * 2,
                  (index >> 8) & 0xFF,
                  index & 0xFF);
}

int bandIndex(QRgb pixel)
{
    return (qGreen(pixel) << 8) | qBlue(pixel);
}

// Deliberately encodes an index far past any page: a fixed bar must never decode
// as page content.
const QColor kBarColor(0x00, 0x7F, 0xE0);

class FakePage : public QWidget
{
public:
    explicit FakePage(QWidget* parent = nullptr)
      : QWidget(parent)
    {
        setAttribute(Qt::WA_OpaquePaintEvent);
    }

    // Hover scenario: repaint the item sitting under the pointer with a highlight
    // tint, the way a CSS :hover / list-row selection would. Only the left half is
    // tinted: the decoder reads columns at 55/70/85%, while the matcher samples all
    // the way across, so the test gets a real recoloured band without corrupting
    // the colour code it proves the stitch with.
    void setHoverEnabled(bool enabled)
    {
        m_hoverEnabled = enabled;
        update();
    }

    // A 56 logical px card/row: big enough that the two stale/live highlight
    // bands clear the strict every-row gate on the first step and the robust
    // path is what keeps the capture going, small enough to stay a minority.
    static constexpr int kHoverItemLogical = 56;

    void paintEvent(QPaintEvent* event) override
    {
        QPainter painter(this);
        const QRect dirty = event->rect();
        const int firstBand = qMax(0, dirty.top() / kBandLogical);
        const int lastBand = dirty.bottom() / kBandLogical;
        for (int band = firstBand; band <= lastBand; ++band) {
            painter.fillRect(
              QRect(0, band * kBandLogical, width(), kBandLogical), bandColor(band));
        }
        // Paragraphs: the text is what makes the pages realistic to match against,
        // and it is kept in the left 45% so the decoding column stays clean.
        QFont font(QStringLiteral("Segoe UI"));
        font.setPixelSize(9);
        painter.setFont(font);
        painter.setPen(Qt::white);
        const int lineStep = kBandLogical * kTextEveryBands;
        const int firstLine = qMax(0, dirty.top() / lineStep);
        const int lastLine = dirty.bottom() / lineStep;
        for (int line = firstLine; line <= lastLine; ++line) {
            const int y = line * lineStep;
            // Deterministic, varied paragraph shapes.
            const int words = 3 + (line * 7) % 6;
            QString text;
            for (int word = 0; word < words; ++word) {
                text += QStringLiteral("w%1 ").arg((line * 31 + word * 17) % 97);
            }
            painter.drawText(QRect(14, y + 3, int(width() * 0.45), lineStep - 4),
                             Qt::AlignLeft | Qt::AlignTop,
                             text.trimmed());
        }
        if (m_hoverEnabled) {
            const QPoint local = mapFromGlobal(QCursor::pos());
            if (rect().contains(local)) {
                const int itemTop =
                  (local.y() / kHoverItemLogical) * kHoverItemLogical;
                painter.fillRect(
                  QRect(0, itemTop, int(width() * 0.5), kHoverItemLogical),
                  QColor(40, 120, 230, 150));
            }
        }
        painter.end();
    }

private:
    bool m_hoverEnabled{ false };
};

// ---------------------------------------------------------------------------
// One instrumented run.
// ---------------------------------------------------------------------------
struct Harness
{
    QStringList log;
    int failures{ 0 };

    void check(const QString& name, bool ok, const QString& detail)
    {
        if (!ok) {
            ++failures;
        }
        log << QStringLiteral("%1 %2 : %3")
                 .arg(ok ? QStringLiteral("OK  ") : QStringLiteral("FAIL"), name, detail);
    }
    void note(const QString& text) { log << QStringLiteral("     ") + text; }
};

struct ScrollTrace
{
    // Sequence of vertical scrollbar values of the fake page. This is the ground
    // truth for "did the wheel reach the window", independent of what the picture
    // shows.
    QVector<int> values;
    int maximum{ 0 };

    QString describe() const
    {
        QStringList steps;
        for (int i = 1; i < values.size(); ++i) {
            const int delta = values.at(i) - values.at(i - 1);
            if (delta != 0) {
                steps << QString::number(delta);
            }
        }
        return QStringLiteral("max=%1 last=%2 steps=%3")
          .arg(maximum)
          .arg(values.isEmpty() ? -1 : values.last())
          .arg(steps.isEmpty() ? QStringLiteral("(none)")
                               : steps.join(QLatin1Char(',')));
    }
};

// Samples the scrollbar while a session runs.
class ScrollWatcher
{
public:
    ScrollWatcher(QScrollArea* area, ScrollTrace* trace)
      : m_area(area)
      , m_trace(trace)
    {
        m_timer.setInterval(150);
        QObject::connect(&m_timer, &QTimer::timeout, [this]() { sample(); });
        m_timer.start();
        sample();
    }
    void stop() { m_timer.stop(); }

private:
    void sample()
    {
        QScrollBar* bar = m_area->verticalScrollBar();
        if (bar == nullptr) {
            return;
        }
        m_trace->maximum = bar->maximum();
        m_trace->values << bar->value();
    }
    QScrollArea* m_area{ nullptr };
    ScrollTrace* m_trace{ nullptr };
    QTimer m_timer;
};

struct Outcome
{
    QImage image;
    QStringList notices;
    QString lastNotice;
    QString pausedNotice;
    int rows{ 0 };
    bool finished{ false };
    bool cancelled{ false };
    bool paused{ false };
    bool timedOut{ false };
    ScrollSession::Mode mode{ ScrollSession::Mode::Manual };
};

// Lets the desktop catch up: a widget added after the window is already visible
// only reaches the screen on the next paint, and the session's first frame is a
// live grab of whatever is there at that moment.
void settle(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

void closeResultWindows()
{
    const QList<QWidget*> widgets = QApplication::topLevelWidgets();
    for (QWidget* widget : widgets) {
        if (widget != nullptr &&
            widget->windowTitle() == QStringLiteral("长截图结果")) {
            widget->close();
        }
    }
}

// Drives one session to the end and hands back everything it said.
//
// Manual mode posts wheel notches the way a user would and stops when the picture
// has stopped growing; auto mode lets the session post them and treats "paused
// because nothing is new any more" as the natural end. The pump plan is a parameter
// so the same driver can play a careful user (one notch a second) and a fast one
// (a burst every 150 ms, the case that used to leave the matcher behind).
Outcome driveSession(ScrollSession* session,
                     bool autoMode,
                     quintptr target,
                     int budgetMs,
                     int pumpMs = 700,
                     int notches = 3,
                     int maxPumps = 0)
{
    Outcome out;
    if (autoMode) {
        session->setMode(ScrollSession::Mode::Auto);
    }
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, [&]() {
        out.timedOut = true;
        loop.quit();
    });
    guard.start(budgetMs);

    QObject::connect(session,
                     &ScrollSession::finished,
                     &loop,
                     [&](const QImage& image) {
                         out.image = image;
                         out.finished = true;
                         loop.quit();
                     });
    QObject::connect(session, &ScrollSession::cancelled, &loop, [&]() {
        out.cancelled = true;
        loop.quit();
    });
    QObject::connect(session,
                     &ScrollSession::noticeChanged,
                     &loop,
                     [&](const QString& text) {
                         out.notices << text;
                         out.lastNotice = text;
                     });
    QObject::connect(session,
                     &ScrollSession::modeChanged,
                     &loop,
                     [&](ScrollSession::Mode mode) { out.mode = mode; });
    QObject::connect(session,
                     &ScrollSession::stateChanged,
                     &loop,
                     [&](ScrollSession::State state) {
                         if (state != ScrollSession::State::Paused) {
                             return;
                         }
                         out.paused = true;
                         out.pausedNotice = out.lastNotice;
                         // "Nothing new" is an answer: keep what is there.
                         QTimer::singleShot(60, session, [session]() {
                             session->requestFinish();
                         });
                     });

    QTimer pump;
    QTimer watch;
    QElapsedTimer sinceGrowth;
    sinceGrowth.start();
    int lastRows = session->rows();
    if (!autoMode) {
        pump.setInterval(pumpMs);
        int pumps = 0;
        QObject::connect(&pump, &QTimer::timeout, &loop, [&]() {
            if (maxPumps > 0 && pumps >= maxPumps) {
                pump.stop();
                return;
            }
            ++pumps;
            postWheel(target, session->region(), notches);
        });
        pump.start();
        watch.setInterval(250);
        QObject::connect(&watch, &QTimer::timeout, &loop, [&]() {
            const int rows = session->rows();
            if (rows != lastRows) {
                lastRows = rows;
                sinceGrowth.restart();
            } else if (sinceGrowth.elapsed() > 2600) {
                session->requestFinish();
            }
        });
        watch.start();
    }

    loop.exec();
    pump.stop();
    watch.stop();
    out.rows = lastRows;
    if (!out.finished && !out.cancelled) {
        // Timed out: stop everything, then report what was captured.
        out.rows = session->rows();
        session->requestCancel();
    }
    return out;
}

struct Rig
{
    QWidget* window{ nullptr };
    QScrollArea* area{ nullptr };
    FakePage* page{ nullptr };
    QWidget* bar{ nullptr };
    int contentHeight{ 0 };

    void destroy()
    {
        if (window != nullptr) {
            window->close();
            window->deleteLater();
            window = nullptr;
        }
    }
};

Rig buildRig(const QRect& screenLogical,
             int contentHeight,
             bool stickyBar,
             bool useScrollBar,
             bool barAtTop = false)
{
    Rig rig;
    rig.contentHeight = contentHeight;
    auto* window = new QWidget(nullptr);
    window->setWindowTitle(QStringLiteral("AIShot scroll target"));
    window->setAttribute(Qt::WA_DeleteOnClose, false);
    const QSize windowSize(600, 480);
    window->setGeometry(QRect(screenLogical.topLeft() + QPoint(70, 70), windowSize));

    auto* page = new FakePage();
    auto* area = new QScrollArea(window);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setVerticalScrollBarPolicy(useScrollBar
                                       ? Qt::ScrollBarAlwaysOn
                                       : Qt::ScrollBarAlwaysOff);
    area->setWidget(page);
    area->setWidgetResizable(false);
    auto* layout = new QVBoxLayout(window);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(area);
    rig.window = window;
    rig.area = area;
    rig.page = page;

    window->show();
    window->raise();
    window->activateWindow();
    // Layout settled: the page has to be exactly as wide as the viewport or a
    // horizontal scrollbar would appear and change the geometry mid-run.
    QApplication::processEvents();
    page->setFixedSize(area->viewport()->width(), contentHeight);
    QApplication::processEvents();

    if (stickyBar) {
        auto* bar = new QWidget(area->viewport());
        bar->setObjectName(QStringLiteral("fakeFixedBar"));
        bar->setAutoFillBackground(true);
        QPalette palette = bar->palette();
        palette.setColor(QPalette::Window, kBarColor);
        bar->setPalette(palette);
        bar->setGeometry(0,
                         barAtTop ? 0 : area->viewport()->height() - kBarLogical,
                         area->viewport()->width(),
                         kBarLogical);
        // A bar holds something. Without a mark inside it, the bar is a uniform strip
        // and is indistinguishable from a blank margin of page background - which the
        // detector must not cut. So the fixture gets a title-like block, kept on the
        // left third: the middle column has to stay pure bar colour, because that is
        // where the result is inspected for bar pixels.
        auto* title = new QWidget(bar);
        title->setAutoFillBackground(true);
        QPalette titlePalette = title->palette();
        titlePalette.setColor(QPalette::Window, Qt::white);
        title->setPalette(titlePalette);
        title->setGeometry(12,
                           kBarLogical / 3,
                           qMax(24, area->viewport()->width() / 4),
                           kBarLogical / 4);
        title->show();
        bar->raise();
        bar->show();
        rig.bar = bar;
    }
    return rig;
}

// How many page bands the page contains, plus slack for the colour of the last
// partial band and for the bar.
int maxBandOf(const Rig& rig)
{
    return rig.contentHeight / kBandLogical + 4;
}

// ---------------------------------------------------------------------------
// Decoding a stitched picture.
//
// For one column of the result: the band index of every row (-1 where the pixel
// is not an exact band colour - a seam, a text glyph, the fixed bar). The run
// structure of that column is the verdict:
//   * consecutive runs must be consecutive indices   (order, no duplicates)
//   * every interior run must be one band tall       (no lost or doubled rows)
// ---------------------------------------------------------------------------
struct StitchReport
{
    bool orderOk{ true };
    bool lengthOk{ true };
    int bands{ 0 };
    int repeats{ 0 };
    int firstBand{ -1 };
    int lastBand{ -1 };
    int unknownRows{ 0 };
    int worstDeviation{ 0 };
    QString detail;
};

StitchReport analyse(const QImage& image, int bandPixels, int maxBand)
{
    StitchReport report;
    if (image.isNull()) {
        report.orderOk = false;
        report.lengthOk = false;
        report.detail = QStringLiteral("empty image");
        return report;
    }
    const QImage rgb = image.format() == QImage::Format_RGB32
                         ? image
                         : image.convertToFormat(QImage::Format_RGB32);
    // Three columns, away from the text (left 45%) and away from the scrollbar.
    const int xs[] = { int(rgb.width() * 0.55), int(rgb.width() * 0.70),
                       int(rgb.width() * 0.85) };
    for (const int x : xs) {
        int previous = -1;   // index of the run being measured
        int runLength = 0;
        int runs = 0;
        int lastSeen = -1;   // survives the unknown rows, for the order test
        int firstBand = -1;
        int lastBand = -1;
        int bands = 0;
        int repeats = 0;
        int worstDeviation = 0;
        bool orderOk = true;
        bool lengthOk = true;
        for (int y = 0; y < rgb.height(); ++y) {
            const QRgb pixel =
              reinterpret_cast<const QRgb*>(rgb.constScanLine(y))[x];
            const int band = bandIndex(pixel);
            const int value = band <= maxBand ? band : -1;
            if (value < 0) {
                ++report.unknownRows;
                previous = -1;
                runLength = 0;
                continue;
            }
            if (value == previous) {
                ++runLength;
                continue;
            }
            if (runLength > 0) {
                ++runs;
                // The first run is the partial band at the top of the window; the
                // last one is partial at the bottom. Everything between has to be
                // exactly one band tall, which is what proves no row was lost or
                // doubled at a seam.
                if (runs > 1) {
                    const int deviation = qAbs(runLength - bandPixels);
                    worstDeviation = qMax(worstDeviation, deviation);
                    if (deviation > 3) {
                        lengthOk = false;
                    }
                }
            }
            if (lastSeen >= 0) {
                if (value == lastSeen) {
                    // The strip that follows a spliced-in fixed bar starts on the
                    // page row the bar was covering, which can be the middle of a
                    // band: the band then appears once before and once after the
                    // bar. One such repeat per bar is legitimate.
                    ++repeats;
                } else if (value != lastSeen + 1) {
                    orderOk = false;
                }
            }
            lastSeen = value;
            if (firstBand < 0) {
                firstBand = value;
            }
            lastBand = value;
            ++bands;
            previous = value;
            runLength = 1;
        }
        report.orderOk = report.orderOk && orderOk;
        report.repeats = qMax(report.repeats, repeats);
        report.lengthOk = report.lengthOk && lengthOk;
        report.worstDeviation = qMax(report.worstDeviation, worstDeviation);
        report.bands = qMax(report.bands, bands);
        if (report.firstBand < 0) {
            report.firstBand = firstBand;
        }
        report.lastBand = qMax(report.lastBand, lastBand);
    }
    report.detail = QStringLiteral("%1x%2").arg(image.width()).arg(image.height());
    return report;
}

// Rows whose pixels are the fixed bar, as (first, last) inclusive ranges.
QVector<QPair<int, int>> barRanges(const QImage& image, int bandPixels)
{
    QVector<QPair<int, int>> ranges;
    if (image.isNull()) {
        return ranges;
    }
    const QImage rgb = image.format() == QImage::Format_RGB32
                         ? image
                         : image.convertToFormat(QImage::Format_RGB32);
    // Sample the middle of the picture: the bar spans the viewport width.
    const int x = rgb.width() / 2;
    int start = -1;
    for (int y = 0; y < rgb.height(); ++y) {
        const QRgb pixel = reinterpret_cast<const QRgb*>(rgb.constScanLine(y))[x];
        const bool isBar =
          qAbs(qRed(pixel) - kBarColor.red()) <= 6 &&
          qAbs(qGreen(pixel) - kBarColor.green()) <= 6 &&
          qAbs(qBlue(pixel) - kBarColor.blue()) <= 6;
        if (isBar && start < 0) {
            start = y;
        } else if (!isBar && start >= 0) {
            ranges << qMakePair(start, y - 1);
            start = -1;
        }
    }
    if (start >= 0) {
        ranges << qMakePair(start, rgb.height() - 1);
    }
    Q_UNUSED(bandPixels)
    return ranges;
}

int countExactColor(const QImage& image, const QColor& color)
{
    if (image.isNull()) {
        return 0;
    }
    int count = 0;
    const QImage rgb = image.format() == QImage::Format_RGB32
                         ? image
                         : image.convertToFormat(QImage::Format_RGB32);
    for (int y = 0; y < rgb.height(); ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(rgb.constScanLine(y));
        for (int x = 0; x < rgb.width(); ++x) {
            if (row[x] == color.rgb()) {
                ++count;
            }
        }
    }
    return count;
}

// ---------------------------------------------------------------------------
// Scenarios.
// ---------------------------------------------------------------------------

void reportRegion(Harness& harness, const CaptureRegion& region)
{
    harness.note(QStringLiteral("region logical=%1,%2 %3x%4 physical=%5,%6 %7x%8 "
                                "dpr=%9 screen=%10")
                   .arg(region.logical.x())
                   .arg(region.logical.y())
                   .arg(region.logical.width())
                   .arg(region.logical.height())
                   .arg(region.physical.x())
                   .arg(region.physical.y())
                   .arg(region.physical.width())
                   .arg(region.physical.height())
                   .arg(region.dpr, 0, 'f', 2)
                   .arg(region.screenName));
}

void reportOutcome(Harness& harness, const Outcome& outcome)
{
    harness.note(QStringLiteral("notices: %1")
                   .arg(outcome.notices.isEmpty()
                          ? QStringLiteral("(none)")
                          : outcome.notices.join(QStringLiteral(" | "))));
}

// Plain scrolling over plain content: the basic "does it stitch at all" case. The
// same driver plays the fast variant - the same page scrolled in bursts far quicker
// than one grab a second - because the only difference is the plan.
void runPlainScrolling(Harness& harness,
                       const QRect& screen,
                       qreal dpr,
                       const QString& tag,
                       bool autoMode,
                       int contentHeight,
                       int pumpMs,
                       int notches,
                       int maxPumps,
                       int minBands)
{
    Rig rig = buildRig(screen, contentHeight, false, true);
    CaptureRegion region;
    QString error;
    const QRect client =
      QRect(rig.window->mapToGlobal(QPoint(0, 0)), rig.window->size())
        .adjusted(2, 2, -2, -2);
    if (!resolveRegion(client, &region, &error)) {
        harness.check(tag + QStringLiteral(" region"), false, error);
        rig.destroy();
        return;
    }
    reportRegion(harness, region);
    settle(350);
    // The region has to be ours on screen, not another application's window that
    // happens to sit on top: the wheel would go there and the grabs would show it,
    // and every later check would blame the matcher for it.
    const quintptr onTop = scrollTargetAt(region, false);
    const quintptr ours = static_cast<quintptr>(rig.window->winId());
    if (onTop != ours) {
        harness.check(tag + QStringLiteral(" target is on screen"), false,
                      QStringLiteral("the region is covered by another window "
                                     "(hwnd %1, ours %2)")
                        .arg(onTop)
                        .arg(ours));
        rig.destroy();
        return;
    }

    ScrollSession::Startup startup;
    startup.logicalRect = region.logical;
    startup.firstFrame = grabRegion(region);
    startup.origin = QStringLiteral("e2e");
    ScrollSession* session = ScrollSession::start(startup);
    if (session == nullptr) {
        harness.check(tag + QStringLiteral(" start"), false,
                      QStringLiteral("session refused the region"));
        rig.destroy();
        return;
    }
    const quintptr target = scrollTargetAt(region, false);
    ScrollTrace trace;
    ScrollWatcher watcher(rig.area, &trace);
    const Outcome outcome = driveSession(session,
                                         autoMode,
                                         target,
                                         autoMode ? 150000 : 90000,
                                         pumpMs,
                                         notches,
                                         maxPumps);
    watcher.stop();
    harness.note(QStringLiteral("target scrolled: %1").arg(trace.describe()));
    const int bandPixels = qRound(kBandLogical * dpr);
    const StitchReport report =
      analyse(outcome.image, bandPixels, maxBandOf(rig));

    harness.check(tag + QStringLiteral(" finished"),
                  outcome.finished,
                  outcome.timedOut ? QStringLiteral("timed out, rows=%1").arg(outcome.rows)
                                   : QStringLiteral("state rows=%1").arg(outcome.rows));
    harness.check(tag + QStringLiteral(" width is region width"),
                  !outcome.image.isNull() &&
                    outcome.image.width() == region.physical.width(),
                  QStringLiteral("%1 vs %2")
                    .arg(outcome.image.width())
                    .arg(region.physical.width()));
    harness.check(tag + QStringLiteral(" grew past one screen"),
                  !outcome.image.isNull() &&
                    outcome.image.height() > region.physical.height() + 200,
                  QStringLiteral("%1 rows, viewport %2")
                    .arg(outcome.image.height())
                    .arg(region.physical.height()));
    // A repeat is only allowed where a fixed bar was spliced in (at most one per
    // bar); anything else repeating or jumping is a stitch defect.
    harness.check(tag + QStringLiteral(" band order strictly increasing"),
                  report.orderOk && report.repeats <= 2,
                  QStringLiteral("bands=%1 repeats=%2 %3")
                    .arg(report.bands)
                    .arg(report.repeats)
                    .arg(report.detail));
    harness.check(tag + QStringLiteral(" every band one band tall"),
                  report.lengthOk,
                  QStringLiteral("band=%1px worstDeviation=%2")
                    .arg(bandPixels)
                    .arg(report.worstDeviation));
    const int covered = report.lastBand - report.firstBand + 1;
    harness.check(tag + QStringLiteral(" covered most of the page"),
                  report.bands > 0 && covered >= minBands,
                  QStringLiteral("bands %1..%2 (%3 of %4)")
                    .arg(report.firstBand)
                    .arg(report.lastBand)
                    .arg(covered)
                    .arg(rig.contentHeight / kBandLogical));
    // The frame around the region is the user's accent colour, which is whatever their
    // theme says - so the sentinel is read from the same place the frame is painted
    // from, not hardcoded. (If the accent happens to be the fixture's own ink the
    // check cannot tell them apart; that is reported instead of pretended.)
    const QColor ring = ringColor();
    const int ringPixels = countExactColor(outcome.image, ring);
    const bool ringAmbiguous = ring.red() > 245 && ring.green() > 245 &&
                               ring.blue() > 245;
    harness.check(tag + QStringLiteral(" no window leaked into the picture"),
                  ringPixels == 0 || ringAmbiguous,
                  QStringLiteral("accent %1: %2 pixels in the picture%3")
                    .arg(ring.name())
                    .arg(ringPixels)
                    .arg(ringAmbiguous ? QStringLiteral(" (accent is white, "
                                                        "inconclusive)")
                                       : QString()));
    if (autoMode) {
        // Reaching the bottom has to be reported as the bottom, not as a silent
        // stop and not as "the target ignored us".
        harness.check(tag + QStringLiteral(" bottom reported"),
                      outcome.paused &&
                        outcome.lastNotice.contains(QStringLiteral("底部")),
                      outcome.paused
                        ? outcome.lastNotice
                        : QStringLiteral("never paused, last notice: %1")
                            .arg(outcome.lastNotice));
    }
    reportOutcome(harness, outcome);
    if (outcome.finished && !outcome.image.isNull()) {
        const QString file =
          QDir::tempPath() +
          QStringLiteral("/aishot-scroll-e2e-%1.png").arg(autoMode ? QStringLiteral("auto")
                                                                   : QStringLiteral("manual"));
        outcome.image.save(file);
        harness.note(QStringLiteral("saved %1").arg(file));
    }
    closeResultWindows();
    rig.destroy();
}

// The pointer rests over the region while the page scrolls, so whatever item sits
// under it is painted in its :hover state in every grab: the first grab bakes a
// highlighted strip into the picture, every later grab highlights different
// content, and the overlap disagrees on a minority of rows (two bands on the first
// step). The capture has to keep placing frames through the robust path instead of
// stopping with "对不上".
void runHover(Harness& harness, const QRect& screen, qreal dpr)
{
    const QString tag = QStringLiteral("manual / hover highlight");
    Rig rig = buildRig(screen, 2000, false, true);
    CaptureRegion region;
    QString error;
    const QRect client =
      QRect(rig.window->mapToGlobal(QPoint(0, 0)), rig.window->size())
        .adjusted(2, 2, -2, -2);
    if (!resolveRegion(client, &region, &error)) {
        harness.check(tag + QStringLiteral(" region"), false, error);
        rig.destroy();
        return;
    }
    reportRegion(harness, region);
    const QPoint savedCursor = QCursor::pos();
    QCursor::setPos(region.logical.center());
    rig.page->setHoverEnabled(true);
    // A real page re-hovers whatever scrolls under the pointer, repainting the
    // old and the new hovered item. QScrollArea only repaints the newly exposed
    // strip on scroll, which would leave the first highlight scrolling away with
    // the content; force a repaint so the fixture behaves like a browser.
    QObject::connect(rig.area->verticalScrollBar(), &QScrollBar::valueChanged,
                     rig.page, [page = rig.page](int) { page->update(); });
    QApplication::processEvents();
    settle(400);
    const quintptr onTop = scrollTargetAt(region, false);
    const quintptr ours = static_cast<quintptr>(rig.window->winId());
    if (onTop != ours) {
        QCursor::setPos(savedCursor);
        rig.page->setHoverEnabled(false);
        harness.check(tag + QStringLiteral(" target is on screen"), false,
                      QStringLiteral("the region is covered by another window "
                                     "(hwnd %1, ours %2)")
                        .arg(onTop)
                        .arg(ours));
        rig.destroy();
        return;
    }

    ScrollSession::Startup startup;
    startup.logicalRect = region.logical;
    startup.firstFrame = grabRegion(region);
    startup.origin = QStringLiteral("e2e");
    ScrollSession* session = ScrollSession::start(startup);
    if (session == nullptr) {
        QCursor::setPos(savedCursor);
        rig.page->setHoverEnabled(false);
        harness.check(tag + QStringLiteral(" start"), false,
                      QStringLiteral("session refused the region"));
        rig.destroy();
        return;
    }
    const quintptr target = scrollTargetAt(region, false);
    ScrollTrace trace;
    ScrollWatcher watcher(rig.area, &trace);
    const Outcome outcome =
      driveSession(session, false, target, 90000, 700, 3, 8);
    watcher.stop();
    QCursor::setPos(savedCursor);
    rig.page->setHoverEnabled(false);
    harness.note(QStringLiteral("target scrolled: %1").arg(trace.describe()));
    const int bandPixels = qRound(kBandLogical * dpr);
    const StitchReport report = analyse(outcome.image, bandPixels, maxBandOf(rig));
    const QString noticeText = outcome.notices.join(QStringLiteral(" | "));

    harness.check(tag + QStringLiteral(" finished"), outcome.finished,
                  QStringLiteral("rows=%1").arg(outcome.rows));
    harness.check(tag + QStringLiteral(" hover did not stop the capture"),
                  !noticeText.contains(QStringLiteral("对不上")),
                  noticeText.isEmpty() ? QStringLiteral("no notices") : noticeText);
    harness.check(tag + QStringLiteral(" width is region width"),
                  !outcome.image.isNull() &&
                    outcome.image.width() == region.physical.width(),
                  QStringLiteral("%1 vs %2")
                    .arg(outcome.image.width())
                    .arg(region.physical.width()));
    harness.check(tag + QStringLiteral(" grew well past one screen"),
                  !outcome.image.isNull() &&
                    outcome.image.height() > region.physical.height() + 600,
                  QStringLiteral("%1 rows, viewport %2")
                    .arg(outcome.image.height())
                    .arg(region.physical.height()));
    harness.check(tag + QStringLiteral(" band order strictly increasing"),
                  report.orderOk && report.repeats <= 2,
                  QStringLiteral("bands=%1 repeats=%2 %3")
                    .arg(report.bands)
                    .arg(report.repeats)
                    .arg(report.detail));
    harness.check(tag + QStringLiteral(" every band one band tall"),
                  report.lengthOk,
                  QStringLiteral("band=%1px worstDeviation=%2")
                    .arg(bandPixels)
                    .arg(report.worstDeviation));
    const int covered = report.lastBand - report.firstBand + 1;
    harness.check(tag + QStringLiteral(" covered most of the page"),
                  report.bands > 0 && covered >= 120,
                  QStringLiteral("bands %1..%2 (%3 of %4)")
                    .arg(report.firstBand)
                    .arg(report.lastBand)
                    .arg(covered)
                    .arg(rig.contentHeight / kBandLogical));
    reportOutcome(harness, outcome);
    if (outcome.finished && !outcome.image.isNull()) {
        const QString file =
          QDir::tempPath() + QStringLiteral("/aishot-scroll-e2e-hover.png");
        outcome.image.save(file);
        harness.note(QStringLiteral("saved %1").arg(file));
    }
    closeResultWindows();
    rig.destroy();
}

// Fixed bottom bar inside the captured region: it must appear once, not once per
// seam.
void runStickyBar(Harness& harness, const QRect& screen, qreal dpr)
{
    const QString tag = QStringLiteral("manual / fixed bottom bar");
    Rig rig = buildRig(screen, 2000, true, true);
    CaptureRegion region;
    QString error;
    const QRect client =
      QRect(rig.window->mapToGlobal(QPoint(0, 0)), rig.window->size())
        .adjusted(2, 2, -2, -2);
    if (!resolveRegion(client, &region, &error)) {
        harness.check(tag + QStringLiteral(" region"), false, error);
        rig.destroy();
        return;
    }
    reportRegion(harness, region);
    settle(350);
    // The region has to be ours on screen, not another application's window that
    // happens to sit on top: the wheel would go there and the grabs would show it,
    // and every later check would blame the matcher for it.
    const quintptr onTop = scrollTargetAt(region, false);
    const quintptr ours = static_cast<quintptr>(rig.window->winId());
    if (onTop != ours) {
        harness.check(tag + QStringLiteral(" target is on screen"), false,
                      QStringLiteral("the region is covered by another window "
                                     "(hwnd %1, ours %2)")
                        .arg(onTop)
                        .arg(ours));
        rig.destroy();
        return;
    }

    ScrollSession::Startup startup;
    startup.logicalRect = region.logical;
    startup.firstFrame = grabRegion(region);
    startup.origin = QStringLiteral("e2e");
    ScrollSession* session = ScrollSession::start(startup);
    if (session == nullptr) {
        harness.check(tag + QStringLiteral(" start"), false,
                      QStringLiteral("session refused the region"));
        rig.destroy();
        return;
    }
    const quintptr target = scrollTargetAt(region, false);
    ScrollTrace trace;
    ScrollWatcher watcher(rig.area, &trace);
    const Outcome outcome = driveSession(session, false, target, 90000);
    watcher.stop();
    harness.note(QStringLiteral("target scrolled: %1").arg(trace.describe()));
    const int bandPixels = qRound(kBandLogical * dpr);
    const StitchReport report = analyse(outcome.image, bandPixels, maxBandOf(rig));

    harness.check(tag + QStringLiteral(" finished"), outcome.finished,
                  QStringLiteral("rows=%1").arg(outcome.rows));
    harness.check(tag + QStringLiteral(" band order strictly increasing"),
                  report.orderOk,
                  QStringLiteral("bands=%1 %2").arg(report.bands).arg(report.detail));
    // The bar sits at the bottom of the *viewport*. It is chrome, so it must not be
    // stitched into the scrolling area - but it is also part of the window the user
    // asked for a picture of, so the result carries exactly one copy of it, at the
    // very bottom. Anything else means either a bar per seam (left in the stitching)
    // or a bar thrown away (the previous behaviour, which is not what a long
    // screenshot of a window looks like).
    const QVector<QPair<int, int>> ranges = barRanges(outcome.image, bandPixels);
    const int barPixels = qRound(kBarLogical * dpr);
    QString sizes;
    for (const auto& range : ranges) {
        sizes += QStringLiteral("%1..%2(%3) ").arg(range.first).arg(range.second)
                   .arg(range.second - range.first + 1);
    }
    const bool onceAtBottom =
      ranges.size() == 1 && !outcome.image.isNull() &&
      ranges.first().second == outcome.image.height() - 1 &&
      ranges.first().second - ranges.first().first + 1 >= barPixels / 2;
    harness.check(tag + QStringLiteral(" bar kept exactly once, at the bottom"),
                  onceAtBottom,
                  QStringLiteral("runs=%1 sizes=%2").arg(ranges.size()).arg(
                    sizes.isEmpty() ? QStringLiteral("none") : sizes));
    harness.check(tag + QStringLiteral(" content still advances below the bar"),
                  report.bands > 0 && report.lastBand > 150,
                  QStringLiteral("last band %1").arg(report.lastBand));
    reportOutcome(harness, outcome);
    if (outcome.finished && !outcome.image.isNull()) {
        const QString file =
          QDir::tempPath() + QStringLiteral("/aishot-scroll-e2e-sticky.png");
        outcome.image.save(file);
        harness.note(QStringLiteral("saved %1").arg(file));
    }
    closeResultWindows();
    rig.destroy();
}

// A target that cannot scroll at all: auto mode must say "the target is not// A fixed bar at the top of the viewport, scrolled down and then back up.
//
// This is the shape that broke: appends never touch a top bar (it sits in the
// overlap), so the picture simply kept the first frame's copy of it at its top. As
// soon as an upward step prepended content above that copy, the toolbar was no longer
// at the edge - it sat in the middle of the long picture, with the rows it had been
// covering missing underneath it.
//
// The fix is to lift the bar out while stitching - the picture holds the scrolling
// area only, the anchor is corrected by the same number of rows, every later frame is
// skipped by that many rows at the top - and then put the bar back **once**, at the
// top of the result. The result is the window with its scrolling area made taller:
// bar on top, all the content, and (when the page has one) the bottom bar at the very
// bottom.
void runStickyTopBar(Harness& harness, const QRect& screen, qreal dpr)
{
    const QString tag = QStringLiteral("manual / fixed top bar");
    Rig rig = buildRig(screen, 3000, true, true, true);
    CaptureRegion region;
    QString error;
    const QRect client =
      QRect(rig.window->mapToGlobal(QPoint(0, 0)), rig.window->size())
        .adjusted(2, 2, -2, -2);
    if (!resolveRegion(client, &region, &error)) {
        harness.check(tag + QStringLiteral(" region"), false, error);
        rig.destroy();
        return;
    }
    // Start in the middle of the page: the picture has to grow in both directions,
    // which is the only way to see where the bar ended up.
    const int startPixels = 1200;
    rig.area->verticalScrollBar()->setValue(startPixels);
    QApplication::processEvents();
    settle(400);
    reportRegion(harness, region);
    const quintptr onTop = scrollTargetAt(region, false);
    const quintptr ours = static_cast<quintptr>(rig.window->winId());
    if (onTop != ours) {
        harness.check(tag + QStringLiteral(" target is on screen"), false,
                      QStringLiteral("the region is covered by another window "
                                     "(hwnd %1, ours %2)")
                        .arg(onTop)
                        .arg(ours));
        rig.destroy();
        return;
    }

    ScrollSession::Startup startup;
    startup.logicalRect = region.logical;
    startup.firstFrame = grabRegion(region);
    startup.origin = QStringLiteral("e2e");
    ScrollSession* session = ScrollSession::start(startup);
    if (session == nullptr) {
        harness.check(tag + QStringLiteral(" start"), false,
                      QStringLiteral("session refused the region"));
        rig.destroy();
        return;
    }
    const int startRows = session->rows();
    const quintptr target = scrollTargetAt(region, false);

    QEventLoop loop;
    QStringList notices;
    QObject::connect(session, &ScrollSession::noticeChanged, &loop,
                     [&](const QString& text) { notices << text; });
    QTimer pump;
    pump.setInterval(600);
    int steps = 0;
    const int downSteps = 4;
    const int upSteps = 8;
    QObject::connect(&pump, &QTimer::timeout, &loop, [&]() {
        if (steps < downSteps) {
            postWheel(target, region, 3);
            ++steps;
            return;
        }
        if (steps < downSteps + upSteps) {
            postWheel(target, region, -3);
            ++steps;
            return;
        }
        pump.stop();
        QTimer::singleShot(1500, &loop, [&]() { session->requestFinish(); });
    });
    pump.start();
    QTimer::singleShot(90000, &loop, &QEventLoop::quit);
    bool finished = false;
    QImage image;
    QObject::connect(session, &ScrollSession::finished, &loop,
                     [&](const QImage& result) {
                         image = result;
                         finished = true;
                         loop.quit();
                     });
    QObject::connect(session, &ScrollSession::cancelled, &loop, [&]() {
        loop.quit();
    });
    loop.exec();
    pump.stop();

    const int bandPixels = qRound(kBandLogical * dpr);
    const int barPixels = qRound(kBarLogical * dpr);
    const StitchReport report = analyse(image, bandPixels, maxBandOf(rig));
    const int startBand = startPixels / kBandLogical;
    const QVector<QPair<int, int>> ranges = barRanges(image, bandPixels);
    QString sizes;
    for (const auto& range : ranges) {
        sizes += QStringLiteral("%1..%2(%3) ").arg(range.first).arg(range.second)
                   .arg(range.second - range.first + 1);
    }
    const bool onceAtTop = ranges.size() == 1 && !image.isNull() &&
                           ranges.first().first == 0 &&
                           ranges.first().second - ranges.first().first + 1 >=
                             barPixels / 2;

    harness.check(tag + QStringLiteral(" finished"), finished,
                  QStringLiteral("rows=%1").arg(image.height()));
    harness.check(tag + QStringLiteral(" bar kept once, at the top"),
                  onceAtTop,
                  QStringLiteral("runs=%1 sizes=%2").arg(ranges.size()).arg(
                    sizes.isEmpty() ? QStringLiteral("none") : sizes));
    // The order test is what catches the missing rows: it walks the band indices of
    // one column and allows unknown rows (a bar, a caret, a seam) but not a jump. A
    // toolbar spliced in where it does not belong shows up as either bar pixels (the
    // copy is still there) or a jump in the indices (the rows under it were lost).
    harness.check(tag + QStringLiteral(" nothing lost, nothing duplicated"),
                  report.orderOk && report.repeats == 0 && report.lengthOk,
                  QStringLiteral("bands=%1 repeats=%2 worstDeviation=%3 %4")
                    .arg(report.bands)
                    .arg(report.repeats)
                    .arg(report.worstDeviation)
                    .arg(report.detail));
    harness.check(tag + QStringLiteral(" grew downwards"),
                  report.lastBand >= startBand + 40,
                  QStringLiteral("last band %1, started at %2")
                    .arg(report.lastBand)
                    .arg(startBand));
    harness.check(tag + QStringLiteral(" grew upwards past the first frame"),
                  report.firstBand >= 0 && report.firstBand <= startBand - 40,
                  QStringLiteral("first band %1, started at %2")
                    .arg(report.firstBand)
                    .arg(startBand));
    harness.check(tag + QStringLiteral(" the bar was reported, not silently cut"),
                  notices.join(QStringLiteral(" | ")).contains(QStringLiteral("顶栏")),
                  notices.isEmpty() ? QStringLiteral("no notices")
                                    : notices.join(QStringLiteral(" | ")));
    harness.note(QStringLiteral("first frame was %1 rows, result %2; notices: %3")
                   .arg(startRows)
                   .arg(image.height())
                   .arg(notices.isEmpty()
                          ? QStringLiteral("(none)")
                          : notices.mid(qMax(0, notices.size() - 3))
                              .join(QStringLiteral(" | "))));
    if (!image.isNull()) {
        const QString file =
          QDir::tempPath() + QStringLiteral("/aishot-scroll-e2e-topbar.png");
        image.save(file);
        harness.note(QStringLiteral("saved %1").arg(file));
    }
    closeResultWindows();
    rig.destroy();
}


// taking the input" instead of pretending it reached the bottom.
// Esc ends the capture and keeps what has been stitched.
//
// A real key press, not a method call: the session's windows are created without
// activation (so the wheel keeps reaching the window being captured), which means no
// key event ever arrives as a Qt event - the key is polled with GetAsyncKeyState
// instead. If that polling were wrong, or the state machine ignored it, the session
// would simply keep running until the guard timer fired and this would fail.
void runEscape(Harness& harness, const QRect& screen)
{
    const QString tag = QStringLiteral("manual / escape finishes");
    Rig rig = buildRig(screen, 2000, false, true);
    CaptureRegion region;
    QString error;
    const QRect client =
      QRect(rig.window->mapToGlobal(QPoint(0, 0)), rig.window->size())
        .adjusted(2, 2, -2, -2);
    if (!resolveRegion(client, &region, &error)) {
        harness.check(tag + QStringLiteral(" region"), false, error);
        rig.destroy();
        return;
    }
    settle(300);
    ScrollSession::Startup startup;
    startup.logicalRect = region.logical;
    startup.firstFrame = grabRegion(region);
    startup.origin = QStringLiteral("e2e");
    ScrollSession* session = ScrollSession::start(startup);
    if (session == nullptr) {
        harness.check(tag + QStringLiteral(" start"), false,
                      QStringLiteral("session refused the region"));
        rig.destroy();
        return;
    }
    const quintptr target = scrollTargetAt(region, false);

    QEventLoop loop;
    QStringList notices;
    QObject::connect(session, &ScrollSession::noticeChanged, &loop,
                     [&](const QString& text) { notices << text; });
    QTimer pump;
    pump.setInterval(600);
    int steps = 0;
    QObject::connect(&pump, &QTimer::timeout, &loop, [&]() {
        if (steps < 3) {
            postWheel(target, region, 3);
            ++steps;
            return;
        }
        pump.stop();
        // Let the last step land, then press the key the way a user would.
        QTimer::singleShot(700, &loop, []() {
#ifdef Q_OS_WIN
            keybd_event(VK_ESCAPE, 0, 0, 0);
            QTimer::singleShot(150, []() {
                keybd_event(VK_ESCAPE, 0, KEYEVENTF_KEYUP, 0);
            });
#endif
        });
    });
    pump.start();
    // Safety net: with a broken Esc poll the session would run for ever.
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);

    bool finished = false;
    bool cancelled = false;
    QImage image;
    QObject::connect(session, &ScrollSession::finished, &loop,
                     [&](const QImage& result) {
                         image = result;
                         finished = true;
                         loop.quit();
                     });
    QObject::connect(session, &ScrollSession::cancelled, &loop, [&]() {
        cancelled = true;
        loop.quit();
    });
    loop.exec();
    pump.stop();

    harness.check(tag + QStringLiteral(" finished, not cancelled"),
                  finished && !cancelled,
                  QStringLiteral("finished=%1 cancelled=%2")
                    .arg(finished)
                    .arg(cancelled));
    harness.check(tag + QStringLiteral(" kept what was captured"),
                  !image.isNull() &&
                    image.height() > region.physical.height() + 200,
                  QStringLiteral("%1 rows, viewport %2")
                    .arg(image.height())
                    .arg(region.physical.height()));
    harness.check(tag + QStringLiteral(" said why it stopped"),
                  notices.join(QStringLiteral(" | ")).contains(QStringLiteral("Esc")),
                  notices.isEmpty() ? QStringLiteral("no notices")
                                    : notices.mid(qMax(0, notices.size() - 2))
                                        .join(QStringLiteral(" | ")));
    closeResultWindows();
    rig.destroy();
}

void runNoScroll(Harness& harness, const QRect& screen)
{
    const QString tag = QStringLiteral("auto / unscrollable target");
    // Shorter than the viewport: nothing to scroll.
    Rig rig = buildRig(screen, 200, false, true);
    CaptureRegion region;
    QString error;
    const QRect client =
      QRect(rig.window->mapToGlobal(QPoint(0, 0)), rig.window->size())
        .adjusted(2, 2, -2, -2);
    if (!resolveRegion(client, &region, &error)) {
        harness.check(tag + QStringLiteral(" region"), false, error);
        rig.destroy();
        return;
    }
    ScrollSession::Startup startup;
    startup.logicalRect = region.logical;
    startup.firstFrame = grabRegion(region);
    startup.origin = QStringLiteral("e2e");
    ScrollSession* session = ScrollSession::start(startup);
    if (session == nullptr) {
        harness.check(tag + QStringLiteral(" start"), false,
                      QStringLiteral("session refused the region"));
        rig.destroy();
        return;
    }
    // Auto mode, but stop as soon as it gives up on the target: that is the
    // behaviour under test, and finishing by hand would hide it.
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    guard.start(20000);
    QString lastNotice;
    bool fellBack = false;
    QObject::connect(session, &ScrollSession::noticeChanged, &loop,
                     [&](const QString& text) { lastNotice = text; });
    QObject::connect(session, &ScrollSession::modeChanged, &loop,
                     [&](ScrollSession::Mode mode) {
                         if (mode == ScrollSession::Mode::Manual) {
                             fellBack = true;
                             loop.quit();
                         }
                     });
    session->setMode(ScrollSession::Mode::Auto);
    loop.exec();
    guard.stop();
    harness.check(tag + QStringLiteral(" falls back to manual and explains"),
                  fellBack &&
                    lastNotice.contains(QStringLiteral("没有响应")),
                  lastNotice.isEmpty() ? QStringLiteral("no notice") : lastNotice);
    const int rows = session->rows();
    harness.check(tag + QStringLiteral(" nothing appended"),
                  rows > 0 && rows <= region.physical.height() + 4,
                  QStringLiteral("rows=%1 viewport=%2").arg(rows).arg(region.physical.height()));
    session->requestCancel();
    closeResultWindows();
    rig.destroy();
}

// Scrolling back up *inside* what is already captured: every row it shows is in the
// picture, so nothing may be appended and nothing may be duplicated.
void runBackIntoCaptured(Harness& harness, const QRect& screen)
{
    const QString tag = QStringLiteral("manual / scrolling back into the picture");
    Rig rig = buildRig(screen, 2000, false, true);
    CaptureRegion region;
    QString error;
    const QRect client =
      QRect(rig.window->mapToGlobal(QPoint(0, 0)), rig.window->size())
        .adjusted(2, 2, -2, -2);
    if (!resolveRegion(client, &region, &error)) {
        harness.check(tag + QStringLiteral(" region"), false, error);
        rig.destroy();
        return;
    }
    ScrollSession::Startup startup;
    startup.logicalRect = region.logical;
    startup.firstFrame = grabRegion(region);
    startup.origin = QStringLiteral("e2e");
    ScrollSession* session = ScrollSession::start(startup);
    if (session == nullptr) {
        harness.check(tag + QStringLiteral(" start"), false,
                      QStringLiteral("session refused the region"));
        rig.destroy();
        return;
    }
    const quintptr target = scrollTargetAt(region, false);

    QEventLoop loop;
    QStringList notices;
    QObject::connect(session, &ScrollSession::noticeChanged, &loop,
                     [&](const QString& text) { notices << text; });
    // Scroll down a few steps, let them be stitched, then come back up.
    QTimer pump;
    pump.setInterval(650);
    int steps = 0;
    QObject::connect(&pump, &QTimer::timeout, &loop, [&]() {
        if (steps < 6) {
            postWheel(target, region, 3);
            ++steps;
            return;
        }
        pump.stop();
        QTimer::singleShot(1800, &loop, [&]() {
            const int before = session->rows();
            // Up: the same notches with the opposite sign, still inside the range
            // that was captured.
            postWheel(target, region, -6);
            QTimer::singleShot(1800, &loop, [&, before]() {
                const int after = session->rows();
                harness.check(tag + QStringLiteral(" result unchanged"),
                              after == before,
                              QStringLiteral("%1 -> %2 rows").arg(before).arg(after));
                bool told = false;
                for (const QString& notice : notices) {
                    if (notice.contains(QStringLiteral("已采集的范围"))) {
                        told = true;
                    }
                }
                harness.check(tag + QStringLiteral(" explained, not complained"),
                              told,
                              notices.isEmpty() ? QStringLiteral("no notices")
                                                : notices.join(QStringLiteral(" | ")));
                session->requestCancel();
                loop.quit();
            });
        });
    });
    pump.start();
    // Safety net so a bug cannot hang the harness.
    QTimer::singleShot(45000, &loop, &QEventLoop::quit);
    loop.exec();
    pump.stop();
    closeResultWindows();
    rig.destroy();
}

// Starting in the middle of the page and scrolling *up* past the first capture: the
// rows above it have to be prepended, in order, exactly once. This is the direction
// the first version of the feature refused outright.
void runUpward(Harness& harness, const QRect& screen, qreal dpr)
{
    const QString tag = QStringLiteral("manual / scrolling up");
    Rig rig = buildRig(screen, 3000, false, true);
    CaptureRegion region;
    QString error;
    const QRect client =
      QRect(rig.window->mapToGlobal(QPoint(0, 0)), rig.window->size())
        .adjusted(2, 2, -2, -2);
    if (!resolveRegion(client, &region, &error)) {
        harness.check(tag + QStringLiteral(" region"), false, error);
        rig.destroy();
        return;
    }
    // Start below the top of the page, so "up" reveals content that was never
    // captured instead of immediately hitting the top of the document.
    const int startPixels = 1500;
    rig.area->verticalScrollBar()->setValue(startPixels);
    QApplication::processEvents();
    settle(400);
    reportRegion(harness, region);

    ScrollSession::Startup startup;
    startup.logicalRect = region.logical;
    startup.firstFrame = grabRegion(region);
    startup.origin = QStringLiteral("e2e");
    ScrollSession* session = ScrollSession::start(startup);
    if (session == nullptr) {
        harness.check(tag + QStringLiteral(" start"), false,
                      QStringLiteral("session refused the region"));
        rig.destroy();
        return;
    }
    const int startRows = session->rows();
    const quintptr target = scrollTargetAt(region, false);

    QEventLoop loop;
    QStringList notices;
    QObject::connect(session, &ScrollSession::noticeChanged, &loop,
                     [&](const QString& text) { notices << text; });
    QTimer pump;
    pump.setInterval(600);
    int steps = 0;
    bool prependSeen = false;
    QObject::connect(session, &ScrollSession::contentGrown, &loop,
                     [&](const QImage&, int rows) {
                         if (rows > startRows) {
                             prependSeen = true;
                         }
                     });
    QObject::connect(&pump, &QTimer::timeout, &loop, [&]() {
        // Five bursts of three notches up: 900 logical pixels, comfortably more
        // than the first frame (476) but still well inside the page.
        if (steps < 5) {
            postWheel(target, region, -3);
            ++steps;
            return;
        }
        pump.stop();
        QTimer::singleShot(1500, &loop, [&]() { session->requestFinish(); });
    });
    pump.start();
    QTimer::singleShot(60000, &loop, &QEventLoop::quit);
    bool finished = false;
    QImage image;
    QObject::connect(session, &ScrollSession::finished, &loop,
                     [&](const QImage& result) {
                         image = result;
                         finished = true;
                         loop.quit();
                     });
    QObject::connect(session, &ScrollSession::cancelled, &loop, [&]() {
        loop.quit();
    });
    loop.exec();
    pump.stop();

    const int bandPixels = qRound(kBandLogical * dpr);
    const StitchReport report = analyse(image, bandPixels, maxBandOf(rig));
    const int startBand = startPixels / kBandLogical;
    harness.check(tag + QStringLiteral(" finished"), finished,
                  QStringLiteral("rows=%1").arg(image.height()));
    harness.check(tag + QStringLiteral(" picture grew upwards"),
                  !image.isNull() && image.height() > startRows + 200,
                  QStringLiteral("%1 rows, first frame was %2")
                    .arg(image.height())
                    .arg(startRows));
    harness.check(tag + QStringLiteral(" bands above the first frame are there"),
                  report.firstBand >= 0 && report.firstBand <= startBand - 40,
                  QStringLiteral("first band %1, started at %2")
                    .arg(report.firstBand)
                    .arg(startBand));
    harness.check(tag + QStringLiteral(" nothing lost, nothing duplicated"),
                  report.orderOk && report.repeats == 0 && report.lengthOk,
                  QStringLiteral("bands=%1 repeats=%2 worstDeviation=%3 %4")
                    .arg(report.bands)
                    .arg(report.repeats)
                    .arg(report.worstDeviation)
                    .arg(report.detail));
    harness.check(tag + QStringLiteral(" the original first frame is still inside"),
                  report.lastBand >= startBand,
                  QStringLiteral("last band %1, started at %2")
                    .arg(report.lastBand)
                    .arg(startBand));
    harness.check(tag + QStringLiteral(" announced growth"), prependSeen,
                  notices.isEmpty() ? QStringLiteral("no notices")
                                    : notices.join(QStringLiteral(" | ")));
    harness.note(QStringLiteral("notices: %1")
                   .arg(notices.isEmpty() ? QStringLiteral("(none)")
                                          : notices.join(QStringLiteral(" | "))));
    if (!image.isNull()) {
        const QString file =
          QDir::tempPath() + QStringLiteral("/aishot-scroll-e2e-upward.png");
        image.save(file);
        harness.note(QStringLiteral("saved %1").arg(file));
    }
    closeResultWindows();
    rig.destroy();
}

// Cancel in the middle: everything has to stop, no window may be left behind.
void runCancel(Harness& harness, const QRect& screen)
{
    const QString tag = QStringLiteral("cancel mid-session");
    Rig rig = buildRig(screen, 2000, false, true);
    CaptureRegion region;
    QString error;
    const QRect client =
      QRect(rig.window->mapToGlobal(QPoint(0, 0)), rig.window->size())
        .adjusted(2, 2, -2, -2);
    if (!resolveRegion(client, &region, &error)) {
        harness.check(tag + QStringLiteral(" region"), false, error);
        rig.destroy();
        return;
    }
    ScrollSession::Startup startup;
    startup.logicalRect = region.logical;
    startup.firstFrame = grabRegion(region);
    startup.origin = QStringLiteral("e2e");
    ScrollSession* session = ScrollSession::start(startup);
    if (session == nullptr) {
        harness.check(tag + QStringLiteral(" start"), false,
                      QStringLiteral("session refused the region"));
        rig.destroy();
        return;
    }
    QEventLoop loop;
    bool cancelledSignal = false;
    bool finishedSignal = false;
    QObject::connect(session, &ScrollSession::cancelled, &loop, [&]() {
        cancelledSignal = true;
        loop.quit();
    });
    QObject::connect(session, &ScrollSession::finished, &loop, [&](const QImage&) {
        finishedSignal = true;
        loop.quit();
    });
    QTimer::singleShot(1200, &loop, [&]() { session->requestCancel(); });
    QTimer::singleShot(6000, &loop, &QEventLoop::quit);
    loop.exec();
    harness.check(tag + QStringLiteral(" cancelled signal"), cancelledSignal,
                  cancelledSignal ? QStringLiteral("received")
                                  : QStringLiteral("missing"));
    harness.check(tag + QStringLiteral(" no result emitted"), !finishedSignal,
                  finishedSignal ? QStringLiteral("finished was emitted")
                                 : QStringLiteral("clean"));
    // The session deletes itself through deleteLater(); let that happen, then make
    // sure none of its windows are still on screen.
    QApplication::processEvents();
    int leftovers = 0;
    const QList<QWidget*> widgets = QApplication::topLevelWidgets();
    for (QWidget* widget : widgets) {
        if (widget != nullptr && widget->isVisible() &&
            (widget->windowTitle() == QStringLiteral("长截图") ||
             widget->windowTitle() == QStringLiteral("采集区"))) {
            ++leftovers;
        }
    }
    harness.check(tag + QStringLiteral(" no window left behind"), leftovers == 0,
                  QStringLiteral("%1 visible").arg(leftovers));
    closeResultWindows();
    rig.destroy();
}

} // namespace

int runScrollE2E()
{
    Harness harness;
    const QList<QScreen*> screens = QGuiApplication::screens();
    if (screens.isEmpty()) {
        qInfo().noquote() << "scroll-e2e: no screens";
        return 1;
    }
    int index = 0;
    const QByteArray requested = qgetenv("AISHOT_SCROLL_E2E_SCREEN");
    if (!requested.isEmpty()) {
        index = qBound(0, QString::fromLatin1(requested).toInt(), screens.size() - 1);
    }
    QScreen* screen = screens.at(index);
    const qreal dpr = screen->devicePixelRatio();
    harness.log << QStringLiteral("== screen %1 (%2) %3x%4 logical, dpr %5, %6x%7 physical")
                     .arg(index)
                     .arg(screen->name())
                     .arg(screen->geometry().width())
                     .arg(screen->geometry().height())
                     .arg(dpr, 0, 'f', 2)
                     .arg(qRound(screen->geometry().width() * dpr))
                     .arg(qRound(screen->geometry().height() * dpr));

    // One case at a time while working on a failure; everything by default.
    const QString only =
      QString::fromLatin1(qgetenv("AISHOT_SCROLL_E2E_ONLY")).toLower();
    const auto wanted = [&only](const char* name) {
        return only.isEmpty() || only == QLatin1String(name);
    };
    QApplication::setQuitOnLastWindowClosed(false);
    if (wanted("manual")) {
        runPlainScrolling(harness, screen->geometry(), dpr,
                          QStringLiteral("manual / plain page"), false, 2000, 700, 3,
                          0, 200);
    }
    if (wanted("auto")) {
        runPlainScrolling(harness, screen->geometry(), dpr,
                          QStringLiteral("auto / plain page"), true, 2000, 700, 3, 0,
                          200);
    }
    if (wanted("fast")) {
        // A burst every 120 ms without pausing until the page ends: about two
        // viewports a second, and - unlike the careful case - the picture never has a
        // chance to settle. This is the shape the first version could not follow at
        // all (it only sampled after two still frames, so the first sample after a
        // continuous scroll was a whole screen away from its baseline). Nothing may
        // be lost between two bursts.
        runPlainScrolling(harness, screen->geometry(), dpr,
                          QStringLiteral("manual / fast scrolling"), false, 4000, 120,
                          2, 30, 400);
    }
    if (wanted("sticky")) {
        runStickyBar(harness, screen->geometry(), dpr);
    }
    if (wanted("hover")) {
        runHover(harness, screen->geometry(), dpr);
    }
    if (wanted("topbar")) {
        runStickyTopBar(harness, screen->geometry(), dpr);
    }
    if (wanted("noscroll")) {
        runNoScroll(harness, screen->geometry());
    }
    if (wanted("upward")) {
        runUpward(harness, screen->geometry(), dpr);
    }
    if (wanted("backward")) {
        runBackIntoCaptured(harness, screen->geometry());
    }
    if (wanted("cancel")) {
        runCancel(harness, screen->geometry());
    }
    if (wanted("escape")) {
        runEscape(harness, screen->geometry());
    }

    harness.log << QStringLiteral("== %1 failure(s)").arg(harness.failures);
    const QString text = harness.log.join(QLatin1Char('\n'));
    qInfo().noquote() << text;
    QFile out(QDir::tempPath() + QStringLiteral("/aishot-scroll-e2e.txt"));
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        out.write(text.toUtf8());
        out.close();
    }
    AiLog::info(QStringLiteral("scroll-e2e: %1").arg(text));
    return harness.failures;
}

} // namespace scroll
