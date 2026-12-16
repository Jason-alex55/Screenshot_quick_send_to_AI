// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "scrollsession.h"

#include "ai/ailogging.h"
#include "scroll/scrollcanvas.h"
#include "scroll/scrollwindow.h"

#include <QCoreApplication>
#include <QElapsedTimer>

#include <cstring>
#include <QDir>
#include <QGuiApplication>
#include <QMessageBox>
#include <QMetaObject>
#include <QRunnable>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>

namespace scroll {

namespace {

// Capture cadence. Two grabs a tick apart must be far enough for the whole pipeline
// (grab, place, copy the new strip) to finish, and close enough that a fast scroll
// cannot move the content further than the picture can reach. 70 ms holds both: a
// burst of wheel notches moves a few hundred rows, the picture keeps everything.
constexpr int kTickMs = 70;
// When the screen has not changed for a while there is nothing to place, and a grab
// costs real time (a few milliseconds, or tens of them on a desktop without a GPU).
// Backing off keeps an idle session quiet without making the next scroll late: half a
// second of not looking still leaves the picture able to bridge the first step.
constexpr int kIdleTickMs = 150;
constexpr int kIdleTicksBeforeBackoff = 8;
// A frame that differs by less than this from the grab before it has nothing to
// add: nothing on screen moved (a still page, an animation that stopped, a caret).
constexpr qreal kNewContentDelta = 1.2;
constexpr int kAutoStepMs = 700;
constexpr int kAutoNotches = 3;
constexpr int kPreviewMs = 250;
// Three scroll steps without a single new row: either the end of the content or a
// window that never received our input. The two are told apart by whether the
// picture ever moved at all.
constexpr int kIdleStepsBeforePause = 3;
// How many consecutive grabs are inspected for fixed bars before the question is
// closed. A pair taken mid-scroll can hide a bar behind a half painted frame, so
// one look is not enough - but a page without bars must not be inspected forever.
constexpr int kBandAttempts = 8;
// Signature sampling width. The matcher works on this, the canvas stores it.
constexpr int kSignatureColumns = 64;

QString humanRows(int rows)
{
    return QStringLiteral("%1 行").arg(rows);
}

} // namespace

// ---------------------------------------------------------------------------
// AnchorJob - one placement on a worker thread.
//
// The frame and the picture's signature are handed over as images; the signature is
// an independent copy, so the session can keep appending while this runs. The result
// comes back through a queued invocation on the GUI thread and carries the
// generation it started with, which is how a cancelled session ignores work that was
// already in flight.
// ---------------------------------------------------------------------------
class AnchorJob : public QRunnable
{
public:
    AnchorJob(QImage frame,
              QImage signature,
              MatchParams params,
              bool hasHint,
              int hint,
              int hintRadius,
              quint64 generation,
              ScrollSession* owner)
      : m_frame(std::move(frame))
      , m_signature(std::move(signature))
      , m_params(params)
      , m_hasHint(hasHint)
      , m_hint(hint)
      , m_hintRadius(hintRadius)
      , m_generation(generation)
      , m_owner(owner)
    {}

    void run() override
    {
        QElapsedTimer clock;
        clock.start();
        const RowSignature picture = RowSignature::view(m_signature.constBits(),
                                                        m_signature.bytesPerLine(),
                                                        m_signature.height(),
                                                        m_signature.width());
        const CanvasMatchResult result =
          m_hasHint ? matchFrameToCanvas(m_frame, picture, m_params, m_hint,
                                         m_hintRadius)
                    : matchFrameToCanvas(m_frame, picture, m_params);
        ScrollSession* owner = m_owner;
        if (owner == nullptr) {
            return;
        }
        if (qEnvironmentVariableIsSet("AISHOT_SCROLL_TRACE")) {
            AiLog::info(QStringLiteral("scroll: job took %1 ms (picture %2 rows)")
                          .arg(clock.elapsed())
                          .arg(m_signature.height()));
        }
        const quint64 generation = m_generation;
        QImage frame = m_frame;
        QMetaObject::invokeMethod(
          owner,
          [owner, result, frame, generation]() {
              owner->handleMatchResult(generation, result, frame);
          },
          Qt::QueuedConnection);
    }

private:
    QImage m_frame;
    QImage m_signature;
    MatchParams m_params;
    bool m_hasHint{ false };
    int m_hint{ 0 };
    int m_hintRadius{ 0 };
    quint64 m_generation{ 0 };
    ScrollSession* m_owner{ nullptr };
};

// ---------------------------------------------------------------------------

ScrollSession::ScrollSession(QObject* parent)
  : QObject(parent)
{
    m_tickTimer = new QTimer(this);
    m_tickTimer->setSingleShot(true);
    m_tickTimer->setTimerType(Qt::PreciseTimer);
    connect(m_tickTimer, &QTimer::timeout, this, &ScrollSession::onTick);

    m_autoTimer = new QTimer(this);
    m_autoTimer->setSingleShot(true);
    connect(m_autoTimer, &QTimer::timeout, this, &ScrollSession::onAutoScroll);

    m_previewTimer = new QTimer(this);
    m_previewTimer->setInterval(kPreviewMs);
    connect(m_previewTimer, &QTimer::timeout, this, &ScrollSession::onPreviewTick);

    // While running, the capture tick already polls Esc. Paused sessions stop every
    // timer, so a slow watch of its own keeps Esc working - and "paused" is exactly the
    // state in which a user is most likely to decide the picture is finished.
    m_escapeTimer = new QTimer(this);
    m_escapeTimer->setInterval(200);
    connect(m_escapeTimer, &QTimer::timeout, this, [this]() {
        if (m_state != State::Paused || !escapePressed()) {
            return;
        }
        setNotice(QObject::tr("Esc：结束采集，正在生成长图"));
        requestFinish();
    });
}

ScrollSession::~ScrollSession()
{
    stopTimers();
    delete m_canvas;
    m_canvas = nullptr;
    if (m_window != nullptr) {
        m_window->deleteLater();
        m_window = nullptr;
    }
    AiLog::info(QStringLiteral("scroll: session destroyed"));
}

ScrollSession* ScrollSession::start(const Startup& startup)
{
    auto* session = new ScrollSession(nullptr);
    if (!session->begin(startup)) {
        delete session;
        return nullptr;
    }
    return session;
}

bool ScrollSession::begin(const Startup& startup)
{
    // Swallow the Esc state as it is right now: a key that was already down when the
    // session started (from closing a dialog with Esc, say) is not a request to finish
    // a capture that has not begun yet.
    escapePressed();

    QString error;
    if (!resolveRegion(startup.logicalRect, &m_region, &error)) {
        QMessageBox::warning(nullptr, QObject::tr("长截图"), error);
        AiLog::warn(QStringLiteral("scroll: rejected region: %1").arg(error));
        return false;
    }
    AiLog::info(QStringLiteral("scroll: region logical=%1,%2 %3x%4 physical=%5,%6 "
                              "%7x%8 dpr=%9 screen=%10")
                  .arg(m_region.logical.x())
                  .arg(m_region.logical.y())
                  .arg(m_region.logical.width())
                  .arg(m_region.logical.height())
                  .arg(m_region.physical.x())
                  .arg(m_region.physical.y())
                  .arg(m_region.physical.width())
                  .arg(m_region.physical.height())
                  .arg(m_region.dpr, 0, 'f', 2)
                  .arg(m_region.screenName));

    // The first frame is a *live* grab of the region, not the overlay's crop: both
    // are the same pixels, but this way the first frame comes from the same
    // function as every later one, so size and scale cannot disagree by rounding.
    QImage first = grabRegion(m_region);
    if (first.isNull() && !startup.firstFrame.isNull() &&
        startup.firstFrame.size() == m_region.physical.size()) {
        first = startup.firstFrame;
        AiLog::warn(QStringLiteral("scroll: live grab failed, using the overlay "
                                   "crop as the first frame"));
    }
    if (first.isNull()) {
        QMessageBox::warning(nullptr,
                             QObject::tr("长截图"),
                             QObject::tr("无法采集选区内容（屏幕被锁定或选区已"
                                         "移出桌面）。"));
        return false;
    }

    m_canvas = new StitchCanvas(first.width(), kSignatureColumns, m_memoryBudget);
    m_canvas->reset(first);
    m_previousGrab = first;
    m_reference = QImage();
    m_targetChild = scrollTargetAt(m_region, false);
    m_targetRoot = scrollTargetAt(m_region, true);

    ensureWindow();
    setState(State::Running);
    setNotice(QObject::tr("滚动选区里的内容即可：往上滚、往下滚都能拼，滚到哪儿"
                          "拼到哪儿"));
    m_previewTimer->start();
    // Give the overlay time to be really gone before the first live grab.
    QTimer::singleShot(350, this, [this]() {
        if (m_state == State::Running) {
            m_tickClock.invalidate();
            armTick();
        }
    });
    AiLog::info(QStringLiteral("scroll: session started, %1x%2, target child=%3 root=%4")
                  .arg(first.width())
                  .arg(first.height())
                  .arg(m_targetChild)
                  .arg(m_targetRoot));
    return true;
}

int ScrollSession::rows() const
{
    return m_canvas != nullptr ? m_canvas->rows() : 0;
}

QSize ScrollSession::resultSize() const
{
    return m_canvas != nullptr ? QSize(m_canvas->width(), m_canvas->rows())
                               : QSize();
}

void ScrollSession::setMemoryBudget(qint64 bytes)
{
    m_memoryBudget = qMax<qint64>(bytes, 4LL * 1024 * 1024);
}

void ScrollSession::setState(State state)
{
    if (m_state == state) {
        return;
    }
    m_state = state;
    emit stateChanged(state);
    if (m_window != nullptr) {
        m_window->setState(state, m_mode);
    }
    if (m_escapeTimer != nullptr) {
        if (state == State::Paused) {
            m_escapeTimer->start();
        } else {
            m_escapeTimer->stop();
        }
    }
}

void ScrollSession::setNotice(const QString& text)
{
    if (m_notice == text) {
        return;
    }
    m_notice = text;
    emit noticeChanged(text);
    if (m_window != nullptr) {
        m_window->setStatus(text);
    }
}

// Cadence, not interval. A repeating 70 ms timer does not compensate for the grab
// that runs inside it: on a slow desktop one grab takes as long as the interval, the
// next tick arrives 140 ms later, and the content has moved twice as far as the
// picture can bridge. Arming the next tick from the end of the last one keeps the
// period at the intended 70 ms however long the work took - and degrades to "as fast
// as this machine can" instead of halving the sampling rate.
void ScrollSession::armTick()
{
    if (m_state != State::Running || m_tickTimer == nullptr) {
        return;
    }
    const int interval =
      m_idleTicks >= kIdleTicksBeforeBackoff ? kIdleTickMs : kTickMs;
    const qint64 spent = m_tickClock.isValid() ? m_tickClock.elapsed() : interval;
    m_tickTimer->start(int(std::clamp<qint64>(interval - spent, 0, interval)));
}

void ScrollSession::stopTimers()
{
    if (m_tickTimer != nullptr) {
        m_tickTimer->stop();
    }
    if (m_autoTimer != nullptr) {
        m_autoTimer->stop();
    }
    if (m_previewTimer != nullptr) {
        m_previewTimer->stop();
    }
}

void ScrollSession::ensureWindow()
{
    if (m_window != nullptr) {
        return;
    }
    m_window = new ScrollWindow(m_region);
    connect(m_window, &ScrollWindow::modeRequested, this, [this](int mode) {
        setMode(mode == 1 ? Mode::Auto : Mode::Manual);
    });
    connect(m_window, &ScrollWindow::pauseRequested, this, [this]() {
        togglePause();
    });
    connect(m_window, &ScrollWindow::finishRequested, this, [this]() {
        requestFinish();
    });
    connect(m_window, &ScrollWindow::cancelRequested, this, [this]() {
        requestCancel();
    });
    connect(m_window, &ScrollWindow::bandsChanged, this, [this](int top, int bottom) {
        setIgnoreBands(top, bottom);
    });
    // A closed control bar means "stop this", never "keep capturing invisibly".
    connect(m_window, &QObject::destroyed, this, [this]() {
        m_window = nullptr;
        if (m_state == State::Running || m_state == State::Paused) {
            requestCancel();
        }
    });
    m_window->setState(m_state, m_mode);
    m_window->show();
    m_window->raise();

    if (m_ring == nullptr) {
        m_ring = new ScrollRegionRing(m_region.logical);
        m_ring->show();
    }
}

void ScrollSession::setMode(Mode mode)
{
    if (m_targetChild == 0 && m_targetRoot == 0) {
        // No window under the region: there is nothing to post to, and saying
        // "auto" before finding out would leave the UI (and any caller watching
        // modeChanged) describing a mode that is not in effect.
        if (mode == Mode::Auto) {
            mode = Mode::Manual;
            setNotice(QObject::tr("选区下面没有找到窗口，自动滚动不可用，"
                                  "请手动滚动"));
        }
    }
    if (m_mode == mode) {
        return;
    }
    m_mode = mode;
    emit modeChanged(mode);
    if (m_window != nullptr) {
        m_window->setState(m_state, m_mode);
    }
    if (mode == Mode::Auto) {
        setNotice(QObject::tr("自动滚动中：每步 %1 格，有新内容就继续")
                    .arg(kAutoNotches));
        m_idleSteps = 0;
        m_rowsAfterPost = -1;
        scheduleAutoScroll(300);
    } else {
        m_autoTimer->stop();
        setNotice(QObject::tr("手动滚动：在选区里滚轮，往上往下都能拼"));
    }
}

void ScrollSession::togglePause()
{
    if (m_state == State::Running) {
        stopTimers();
        setState(State::Paused);
        setNotice(QObject::tr("已暂停：画面保持不变，可继续或完成"));
    } else if (m_state == State::Paused) {
        setState(State::Running);
        m_tickClock.invalidate();
        armTick();
        m_previewTimer->start();
        if (m_mode == Mode::Auto) {
            m_idleSteps = 0;
            m_rowsAfterPost = -1;
            scheduleAutoScroll(400);
        }
        setNotice(QObject::tr("继续采集"));
    }
}

void ScrollSession::setIgnoreBands(int top, int bottom)
{
    const int maxTop = m_region.physical.height() / 3;
    const int maxBottom = m_region.physical.height() / 3;
    m_ignoreTop = qBound(0, top, maxTop);
    m_ignoreBottom = qBound(0, bottom, maxBottom);
    m_bandsDetected = true; // a manual range wins over the automatic guess
    if (m_state != State::Finished && m_state != State::Cancelled) {
        // The bars are still on screen (they are the one thing that never moves), so
        // the strips the result needs can be taken now, with the numbers the user
        // just typed.
        captureBars(grabRegion(m_region));
    }
    if (m_canvas != nullptr) {
        // Same two rules as the automatic path: a bar can only be cut out of the
        // picture while the picture has nothing above/below it that came from a
        // frame which already had the bar skipped.
        if (m_ignoreTop > 0 && m_prependsDone == 0) {
            m_canvas->trimTop(m_ignoreTop);
            m_hasAnchor = false; // the hint is in the coordinates of the old picture
        }
        if (m_ignoreBottom > 0 && m_appendsDone == 0) {
            m_canvas->trimBottom(m_ignoreBottom);
        }
    }
    AiLog::info(QStringLiteral("scroll: ignore top=%1 bottom=%2")
                  .arg(m_ignoreTop)
                  .arg(m_ignoreBottom));
    setNotice(QObject::tr("顶栏 %1 行、底栏 %2 行不参与拼接，成图里各保留一次")
                .arg(m_ignoreTop)
                .arg(m_ignoreBottom));
}

MatchParams ScrollSession::matcherParams() const
{
    MatchParams params;
    params.columns = kSignatureColumns;
    params.ignoreTop = m_ignoreTop;
    params.ignoreBottom = m_ignoreBottom;
    params.minOverlapPx = qMax(40, m_region.physical.height() / 16);
    return params;
}

void ScrollSession::onTick()
{
    if (m_state != State::Running || m_canvas == nullptr) {
        return;
    }
    if (escapePressed()) {
        // Esc ends the capture and keeps what has been stitched. Polled rather than
        // hooked: our windows never take activation, so the key would otherwise go to
        // the window being captured and this process would never see it.
        setNotice(QObject::tr("Esc：结束采集，正在生成长图"));
        requestFinish();
        return;
    }
    if (m_jobBusy) {
        // The worker is still placing the last frame; look again shortly. The grab
        // is what costs, so there is nothing to gain by grabbing now and dropping it.
        m_tickTimer->start(15);
        return;
    }
    m_tickClock.start();
    QElapsedTimer timer;
    timer.start();
    const QImage frame = grabRegion(m_region);
    if (frame.isNull()) {
        setNotice(QObject::tr("采集失败：选区可能被移出桌面或被锁定"));
        setState(State::Paused);
        return;
    }
    armTick();
    if (frame.width() != m_canvas->width()) {
        // The region changed scale or shape under us (a monitor was switched, the
        // window was moved): one session is one pixel scale, so this one is over.
        setNotice(QObject::tr("选区大小发生了变化，采集已停止"));
        setState(State::Paused);
        return;
    }
    if (!m_previousGrab.isNull() &&
        frameDifference(m_previousGrab, frame) < kNewContentDelta) {
        // Nothing on screen moved since the last grab: there is nothing to place,
        // and asking the matcher would only produce "no change" at this cadence.
        m_previousGrab = frame;
        ++m_idleTicks;
        return;
    }
    m_idleTicks = 0;
    m_reference = m_previousGrab;
    m_previousGrab = frame;

    const QImage signature = m_canvas->signatureForJob();
    if (signature.isNull()) {
        return;
    }
    if (qEnvironmentVariableIsSet("AISHOT_SCROLL_TRACE")) {
        AiLog::info(QStringLiteral("scroll: tick grab=%1ms picture=%2")
                      .arg(timer.elapsed())
                      .arg(m_canvas->rows()));
    }
    m_jobBusy = true;
    m_jobGeneration = m_generation;
    QThreadPool::globalInstance()->start(
      new AnchorJob(frame,
                    signature,
                    matcherParams(),
                    m_hasAnchor,
                    m_lastAnchor,
                    m_region.physical.height(),
                    m_generation,
                    this));
}

void ScrollSession::captureBars(const QImage& frame)
{
    m_topBar = QImage();
    m_bottomBar = QImage();
    if (frame.isNull()) {
        return;
    }
    const int height = frame.height();
    const int top = qBound(0, m_ignoreTop, height / 3);
    const int bottom = qBound(0, m_ignoreBottom, height / 3);
    if (top > 0) {
        m_topBar = frame.copy(0, 0, frame.width(), top);
    }
    if (bottom > 0) {
        m_bottomBar = frame.copy(0, height - bottom, frame.width(), bottom);
    }
}

QImage ScrollSession::withBars(const QImage& content) const
{
    const int top = m_topBar.isNull() ? 0 : m_topBar.height();
    const int bottom = m_bottomBar.isNull() ? 0 : m_bottomBar.height();
    if (content.isNull() || (top == 0 && bottom == 0)) {
        return content;
    }
    const QImage head =
      top > 0 ? m_topBar.convertToFormat(QImage::Format_RGB32) : QImage();
    const QImage tail =
      bottom > 0 ? m_bottomBar.convertToFormat(QImage::Format_RGB32) : QImage();
    QImage result(content.width(), top + content.height() + bottom,
                  QImage::Format_RGB32);
    if (result.isNull()) {
        return content;
    }
    const int bytes = content.width() * 4;
    int row = 0;
    auto blit = [&](const QImage& strip) {
        if (strip.isNull() || strip.width() != content.width()) {
            return;
        }
        for (int i = 0; i < strip.height(); ++i) {
            std::memcpy(result.scanLine(row++), strip.constScanLine(i), bytes);
        }
    };
    blit(head);
    const QImage body = content.format() == QImage::Format_RGB32
                          ? content
                          : content.convertToFormat(QImage::Format_RGB32);
    for (int i = 0; i < body.height(); ++i) {
        std::memcpy(result.scanLine(row++), body.constScanLine(i), bytes);
    }
    blit(tail);
    return result;
}

int ScrollSession::adoptBands(const QImage& frame)
{
    if (m_bandsDetected || m_reference.isNull()) {
        return 0;
    }
    if (++m_bandAttempts > kBandAttempts) {
        m_bandsDetected = true; // stop looking; nothing sticky in this page
        return 0;
    }
    const FixedBands bands = detectFixedBands(m_reference, frame, matcherParams());
    if (!bands.any()) {
        // A pair taken mid-scroll can hide a bar behind a half painted frame, so
        // "nothing found" is not a verdict - the next pair may be clean.
        return 0;
    }
    m_bandsDetected = true;
    const int top = qBound(0, bands.top, m_region.physical.height() / 3);
    const int bottom = qBound(0, bands.bottom, m_region.physical.height() / 3);

    // Both bars are cut out of the *first* frame, and both cuts are only legitimate
    // while nothing has been added in that direction: once a frame has been appended
    // with its own bottom bar skipped, the rows in the picture below the seam belong
    // to the content and cutting them would delete content instead.
    // AISHOT_SCROLL_KEEP_BAR keeps the bars in the picture on purpose: it is the
    // control for "does the test actually bite", and the quickest way to tell a
    // detection problem from a trimming one when a real page misbehaves.
    const bool keepBars = qEnvironmentVariableIsSet("AISHOT_SCROLL_KEEP_BAR");
    int trimmedTop = 0;
    if (top > 0) {
        m_ignoreTop = top;
        if (m_prependsDone == 0 && m_canvas != nullptr && !keepBars) {
            trimmedTop = m_canvas->trimTop(top);
            AiLog::info(QStringLiteral("scroll: first frame trimmed %1 rows at the "
                                      "top")
                          .arg(trimmedTop));
        } else if (!keepBars) {
            // Still worth having: the bar is not in the picture's first frame any
            // more, but every upward step would otherwise prepend a copy of it.
            AiLog::info(QStringLiteral("scroll: top bar %1 rows adopted late (not "
                                      "cut from the picture)")
                          .arg(top));
        }
    }
    if (bottom > 0 && m_appendsDone == 0 && m_canvas != nullptr && !keepBars) {
        m_ignoreBottom = bottom;
        // The first frame was grabbed before anybody knew there was a bar in it, so
        // its bar rows sit at the bottom of the picture pretending to be content.
        // Every seam after this one is placed against the picture's *content* height
        // - leave them in and the whole stitched image is out by one bar height from
        // the first seam on.
        const int dropped = m_canvas->trimBottom(m_ignoreBottom);
        AiLog::info(QStringLiteral("scroll: first frame trimmed by %1 rows")
                      .arg(dropped));
    } else if (bottom > 0) {
        // Too late to be useful, and adopting it now would put a hole of exactly
        // that height into the picture.
        AiLog::info(QStringLiteral("scroll: bottom bar %1 rows seen too late to cut")
                      .arg(bottom));
    }

    captureBars(frame);
    if (m_window != nullptr) {
        m_window->setIgnoreBands(m_ignoreTop, m_ignoreBottom);
    }
    if (m_ignoreTop > 0 || m_ignoreBottom > 0) {
        setNotice(QObject::tr("检测到固定顶栏 %1 行、底栏 %2 行：成图上下各保留一次，"
                              "中间只拼滚动区域；可在控制条上调整")
                    .arg(m_ignoreTop)
                    .arg(m_ignoreBottom));
    }
    AiLog::info(QStringLiteral("scroll: sticky bands top=%1 bottom=%2")
                  .arg(m_ignoreTop)
                  .arg(m_ignoreBottom));
    return trimmedTop;
}

void ScrollSession::failAndMaybeFallBack(const QString& reason)
{
    const bool wasAuto = (m_mode == Mode::Auto);
    if (wasAuto) {
        // Auto only knows how to go one way for ever; a frame it cannot place means
        // the content under it changed (a modal, a new page) and the user has to
        // decide. The reason is set afterwards so it survives the mode's own text.
        setMode(Mode::Manual);
    }
    setNotice(wasAuto ? reason + QObject::tr("（自动滚动已停止）") : reason);
}

void ScrollSession::handleMatchResult(quint64 generation,
                                      const CanvasMatchResult& result,
                                      const QImage& frame)
{
    if (generation != m_generation || m_state != State::Running ||
        m_canvas == nullptr) {
        return; // cancelled, finished or restarted while the job was running
    }
    m_jobBusy = false;

    // Set AISHOT_SCROLL_DUMP to keep the two grabs of a refused placement: the only
    // way to answer "what did the matcher actually see" without guessing.
    if (result.status == CanvasMatchResult::CannotPlace &&
        qEnvironmentVariableIsSet("AISHOT_SCROLL_DUMP") && m_dumpsLeft > 0) {
        --m_dumpsLeft;
        const int index = 4 - m_dumpsLeft;
        m_reference.save(QDir::tempPath() +
                         QStringLiteral("/aishot-scroll-prev-%1.png").arg(index));
        frame.save(QDir::tempPath() +
                   QStringLiteral("/aishot-scroll-next-%1.png").arg(index));
    }

    const bool trace = qEnvironmentVariableIsSet("AISHOT_SCROLL_TRACE");
    if (trace || result.status != CanvasMatchResult::Matched) {
        AiLog::info(QStringLiteral("scroll: %1 anchor=%2 prepend=%3 append=%4 "
                                  "rows=%5 residual=%6 match=%7 confidence=%8 "
                                  "picture=%9 :: %10")
                      .arg(result.statusName())
                      .arg(result.anchor)
                      .arg(result.place.prependRows)
                      .arg(result.place.appendRows)
                      .arg(result.overlap)
                      .arg(result.residual, 0, 'f', 2)
                      .arg(result.rowMatchRatio, 0, 'f', 3)
                      .arg(result.confidence, 0, 'f', 2)
                      .arg(m_canvas->rows())
                      .arg(result.detail));
    }

    switch (result.status) {
        case CanvasMatchResult::Matched: {
            // Bands first, placement second: the frame that revealed the bars is the
            // same frame that must be cut without them, or the first seam already
            // carries a second copy of the toolbar.
            const int trimmedTop = adoptBands(frame);
            // The match was computed against the picture as it was before that
            // trim, and cutting rows off the top moves every row index up by that
            // much. Miss this and the first seam is placed one bar too high.
            const int anchor = result.anchor - trimmedTop;
            const PlaceResult place = placeFrame(anchor,
                                                 frame.height(),
                                                 m_canvas->rows(),
                                                 m_ignoreTop,
                                                 m_ignoreBottom);
            int prepended = 0;
            int appended = 0;
            if (place.prependRows > 0) {
                prepended = m_canvas->prependTop(frame, place.prependFrom,
                                                 place.prependRows);
                if (prepended < place.prependRows) {
                    setNotice(QObject::tr("已达到长图上限，已保留现有内容"));
                    requestFinish();
                    return;
                }
            }
            if (place.appendRows > 0) {
                appended = m_canvas->appendBottom(frame, place.appendFrom,
                                                  place.appendRows);
                if (appended < place.appendRows) {
                    setNotice(QObject::tr("已达到长图上限，已保留现有内容"));
                    requestFinish();
                    return;
                }
            }
            // The hint for the next frame, in the coordinates of the picture as it is
            // now: the prepended rows pushed everything below them down.
            m_lastAnchor = anchor + prepended;
            m_hasAnchor = true;
            if (prepended > 0) {
                ++m_prependsDone;
            }
            if (appended > 0) {
                ++m_appendsDone;
            }
            ++m_movesEverSeen;
            m_postedWithoutEffect = 0;
            m_inputFallbackUsed = false;
            m_reachedBottomNotified = false;
            m_idleSteps = 0;
            m_rowsAfterPost = -1;
            setNotice(QObject::tr("已拼接 %1，共 %2")
                        .arg(humanRows(prepended + appended),
                             humanRows(m_canvas->rows())));
            emit contentGrown(m_canvas->view(), m_canvas->rows());
            maybeFinishOnLimit();
            break;
        }
        case CanvasMatchResult::NoChange:
            // Placed, and it is all in the picture already: the user scrolled back
            // over what he captured. Nothing to append, nothing to complain about.
            m_lastAnchor = result.anchor;
            m_hasAnchor = true;
            setNotice(QObject::tr("这一帧已经在已采集的范围里（共 %1），继续往新"
                                  "内容的方向滚")
                        .arg(humanRows(m_canvas->rows())));
            break;
        case CanvasMatchResult::NoStructure:
            // The reason itself ("no recognisable detail") is in the log; the bar says
            // what the user can do about it.
            failAndMaybeFallBack(
              QObject::tr("画面缺少可识别的细节（纯色或整片空白），判断不了滚动方"
                          "向：已保留现有内容，换一块有文字的选区再试"));
            break;
        case CanvasMatchResult::CannotPlace:
            failAndMaybeFallBack(
              QObject::tr("这一帧和已采集的内容对不上，没法确定位置：已保留现有内"
                          "容，请滚小一点或稍后再试"));
            break;
        case CanvasMatchResult::Invalid:
        default:
            setNotice(QObject::tr("采集异常（%1），已暂停").arg(result.detail));
            setState(State::Paused);
            break;
    }
}

void ScrollSession::maybeFinishOnLimit()
{
    if (m_canvas != nullptr && m_canvas->atLimit()) {
        setNotice(QObject::tr("已达到长图上限（%1 行），已保留现有内容")
                    .arg(m_canvas->maximumRows()));
        requestFinish();
    }
}

void ScrollSession::scheduleAutoScroll(int delayMs)
{
    if (m_state != State::Running || m_mode != Mode::Auto) {
        return;
    }
    m_autoTimer->start(qMax(50, delayMs));
}

void ScrollSession::onAutoScroll()
{
    if (m_state != State::Running || m_mode != Mode::Auto) {
        return;
    }
    if (!windowExists(m_targetChild) && !windowExists(m_targetRoot)) {
        setNotice(QObject::tr("目标窗口已关闭或不可见，已暂停采集，可完成或取消"));
        setState(State::Paused);
        return;
    }
    // Did the previous step produce anything? Asking the canvas rather than a frame
    // comparison matters: with nothing new there is no difference to place, so no
    // result would ever arrive to report "no change".
    const int rows = m_canvas != nullptr ? m_canvas->rows() : 0;
    if (rows == m_rowsAfterPost) {
        ++m_idleSteps;
    } else {
        m_idleSteps = 0;
    }
    m_rowsAfterPost = rows;

    if (m_idleSteps >= kIdleStepsBeforePause) {
        if (m_movesEverSeen == 0) {
            // Nothing has ever moved: the target is not taking our input at all
            // (a canvas app, a game, an admin window, or nothing scrollable here).
            setMode(Mode::Manual);
            setNotice(QObject::tr("目标窗口没有响应滚动输入，已切到手动模式：请手动"
                                  "滚动，或点完成"));
        } else {
            m_reachedBottomNotified = true;
            setState(State::Paused);
            setNotice(QObject::tr("连续 %1 次没有新内容，可能已到达底部：可点完成，"
                                  "或滚动到别的方向再继续")
                        .arg(kIdleStepsBeforePause));
        }
        return;
    }
    // Posting the message is not proof that the target scrolled; the tick loop
    // measures the picture instead. SendInput is only tried once posting has twice
    // produced nothing, because it moves the pointer.
    const bool posted = postWheel(m_targetChild != 0 ? m_targetChild : m_targetRoot,
                                 m_region,
                                 kAutoNotches);
    if (!posted && m_postedWithoutEffect >= 1 && !m_inputFallbackUsed) {
        m_inputFallbackUsed = sendWheelWithInput(m_region, kAutoNotches);
        AiLog::info(QStringLiteral("scroll: posted wheel failed, SendInput=%1")
                      .arg(m_inputFallbackUsed ? "ok" : "failed"));
    } else if (posted) {
        ++m_postedWithoutEffect;
    }
    m_rowsAfterPost = rows;
    scheduleAutoScroll(kAutoStepMs);
}

void ScrollSession::onPreviewTick()
{
    if (m_window == nullptr || m_canvas == nullptr) {
        return;
    }
    // Bars are tiny images kept aside; passing them along costs nothing and the
    // window scales them into the thumbnail without copying the canvas.
    m_window->setPreview(m_canvas->view(), m_canvas->rows(), m_topBar, m_bottomBar);
}

void ScrollSession::requestFinish()
{
    if (m_state == State::Finished || m_state == State::Cancelled) {
        return;
    }
    stopTimers();
    ++m_generation; // ignore anything the worker still has in flight
    m_jobBusy = false;
    const QImage result =
      m_canvas != nullptr ? withBars(m_canvas->view().copy()) : QImage();
    setState(State::Finished);
    tearDown(true);
    if (result.isNull() || result.height() <= 0) {
        AiLog::warn(QStringLiteral("scroll: finish with an empty result"));
        emit cancelled();
        deleteLater();
        return;
    }
    AiLog::info(QStringLiteral("scroll: finished %1x%2")
                  .arg(result.width())
                  .arg(result.height()));
    emit finished(result);
    showScrollResult(result);
    deleteLater();
}

void ScrollSession::requestCancel()
{
    if (m_state == State::Finished || m_state == State::Cancelled) {
        return;
    }
    stopTimers();
    ++m_generation;
    m_jobBusy = false;
    setState(State::Cancelled);
    tearDown(false);
    AiLog::info(QStringLiteral("scroll: cancelled after %1 rows").arg(rows()));
    emit cancelled();
    deleteLater();
}

void ScrollSession::tearDown(bool keepResult)
{
    Q_UNUSED(keepResult)
    stopTimers();
    if (m_window != nullptr) {
        // Disconnect first: destroying the window must not look like the user
        // closing it and trigger a second cancel.
        disconnect(m_window, nullptr, this, nullptr);
        m_window->close();
        m_window->deleteLater();
        m_window = nullptr;
    }
    if (m_ring != nullptr) {
        m_ring->close();
        m_ring->deleteLater();
        m_ring = nullptr;
    }
    if (m_canvas != nullptr) {
        delete m_canvas;
        m_canvas = nullptr;
    }
    m_previousGrab = QImage();
    m_reference = QImage();
}

} // namespace scroll
