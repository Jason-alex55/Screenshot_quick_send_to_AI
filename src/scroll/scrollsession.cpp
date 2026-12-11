// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "scrollsession.h"

#include "ai/ailogging.h"
#include "scroll/scrollmatcher.h"
#include "scroll/scrollwindow.h"

#include <QCoreApplication>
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

// Capture cadence. 120 ms is fast enough to feel live and slow enough that a
// 1200x1200 grab (5.8 MB) plus a match never turns into a busy loop.
constexpr int kTickMs = 120;
// Two consecutive identical grabs = the picture has settled. One is not enough:
// a scroll animation has frames that happen to repeat.
constexpr int kStableTicks = 2;
// A frame has to differ by more than this from the last one we already accepted
// before it is worth a match.
constexpr qreal kNewContentDelta = 1.2;
constexpr int kAutoStepMs = 700;
constexpr int kAutoNotches = 3;
constexpr int kPreviewMs = 250;
// Three scroll steps without a single new row: either the end of the content or a
// window that never received our input. The two are told apart by whether the
// picture ever moved at all.
constexpr int kIdleStepsBeforePause = 3;

QString humanRows(int rows)
{
    return QStringLiteral("%1 行").arg(rows);
}

} // namespace

// ---------------------------------------------------------------------------
// StitchCanvas - the accumulated picture.
//
// Rows are written straight into a preallocated buffer that grows by doubling, so
// appending a 300-row strip never touches the 20,000 rows above it. The image is
// never rescaled: what the user gets is exactly the pixels that came off the
// screen, in the order they appeared.
// ---------------------------------------------------------------------------
class StitchCanvas
{
public:
    void reset(int width, const QImage& firstFrame, qint64 budget)
    {
        m_width = width;
        m_budget = budget;
        m_used = 0;
        m_capacity = 0;
        m_buffer = QImage();
        const int maxRows = maximumRows();
        const int initial = qBound(1, firstFrame.height() * 2, qMax(1, maxRows));
        allocate(initial);
        append(firstFrame, 0, firstFrame.height(), &m_used);
    }

    void allocate(int capacity)
    {
        capacity = qMax(1, capacity);
        QImage buffer(m_width, capacity, QImage::Format_RGB32);
        if (!m_buffer.isNull() && m_used > 0) {
            const int bytes = m_width * 4;
            for (int y = 0; y < m_used; ++y) {
                memcpy(buffer.scanLine(y), m_buffer.constScanLine(y), bytes);
            }
        }
        m_buffer = buffer;
        m_capacity = capacity;
    }

    int maximumRows() const
    {
        return int(std::max<qint64>(1, m_budget / (qint64(m_width) * 4)));
    }

    // Copies `rows` rows of `frame` starting at `startRow` into the canvas.
    // Returns how many rows actually fit; fewer than asked means the budget is
    // exhausted (the caller keeps what it has and finishes).
    int append(const QImage& frame, int startRow, int rows, int* writtenAt)
    {
        const int available = maximumRows() - m_used;
        const int take = qMin(rows, available);
        if (take <= 0) {
            return 0;
        }
        if (m_used + take > m_capacity) {
            int grow = qMax(m_capacity * 2, m_used + take);
            grow = qMin(grow, maximumRows());
            allocate(grow);
        }
        const int bytes = m_width * 4;
        const QImage source = frame.format() == QImage::Format_RGB32
                                ? frame
                                : frame.convertToFormat(QImage::Format_RGB32);
        for (int i = 0; i < take; ++i) {
            memcpy(m_buffer.scanLine(m_used + i),
                   source.constScanLine(startRow + i),
                   bytes);
        }
        if (writtenAt != nullptr) {
            *writtenAt = m_used;
        }
        m_used += take;
        return take;
    }

    // Shallow view of what has been captured. Callers that outlive the next
    // append must copy() it first - that is what finish does, once.
    QImage view() const
    {
        if (m_buffer.isNull() || m_used <= 0) {
            return QImage();
        }
        return QImage(m_buffer.constBits(),
                      m_width,
                      m_used,
                      m_buffer.bytesPerLine(),
                      QImage::Format_RGB32);
    }

    int rows() const { return m_used; }
    int width() const { return m_width; }
    bool atLimit() const { return m_used >= maximumRows(); }

private:
    QImage m_buffer;
    int m_width{ 0 };
    int m_used{ 0 };
    int m_capacity{ 0 };
    qint64 m_budget{ 0 };
};

// ---------------------------------------------------------------------------
// MatchJob - one estimation on a worker thread.
//
// The images are implicitly shared, so handing them over costs nothing; the result
// comes back through a queued invocation on the GUI thread and carries the
// generation it was started with, which is how a cancelled session ignores work
// that was already in flight.
// ---------------------------------------------------------------------------
class MatchJob : public QRunnable
{
public:
    MatchJob(QImage previous,
             QImage next,
             MatchParams params,
             quint64 generation,
             ScrollSession* owner)
      : m_previous(std::move(previous))
      , m_next(std::move(next))
      , m_params(params)
      , m_generation(generation)
      , m_owner(owner)
    {}

    void run() override
    {
        const MatchResult result = matchVertical(m_previous, m_next, m_params);
        ScrollSession* owner = m_owner;
        if (owner == nullptr) {
            return;
        }
        const quint64 generation = m_generation;
        QImage frame = m_next;
        QMetaObject::invokeMethod(
          owner,
          [owner, result, frame, generation]() {
              owner->handleMatchResult(generation, result, frame);
          },
          Qt::QueuedConnection);
    }

private:
    QImage m_previous;
    QImage m_next;
    MatchParams m_params;
    quint64 m_generation{ 0 };
    ScrollSession* m_owner{ nullptr };
};

// ---------------------------------------------------------------------------

ScrollSession::ScrollSession(QObject* parent)
  : QObject(parent)
{
    m_tickTimer = new QTimer(this);
    m_tickTimer->setInterval(kTickMs);
    connect(m_tickTimer, &QTimer::timeout, this, &ScrollSession::onTick);

    m_autoTimer = new QTimer(this);
    m_autoTimer->setSingleShot(true);
    connect(m_autoTimer, &QTimer::timeout, this, &ScrollSession::onAutoScroll);

    m_previewTimer = new QTimer(this);
    m_previewTimer->setInterval(kPreviewMs);
    connect(m_previewTimer, &QTimer::timeout, this, &ScrollSession::onPreviewTick);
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

    m_canvas = new StitchCanvas();
    m_canvas->reset(first.width(), first, m_memoryBudget);
    m_totalRows = m_canvas->rows();
    m_firstFrame = first;
    m_lastRaw = first;
    m_lastCompared = first;
    m_targetChild = scrollTargetAt(m_region, false);
    m_targetRoot = scrollTargetAt(m_region, true);

    ensureWindow();
    setState(State::Running);
    setNotice(QObject::tr("在选区里向上滚动，软件会自动拼接；也可切到自动滚动"));
    m_previewTimer->start();
    // Give the overlay time to be really gone before the first live grab.
    QTimer::singleShot(350, this, [this]() {
        if (m_state == State::Running) {
            m_tickTimer->start();
        }
    });
    AiLog::info(QStringLiteral("scroll: session started, target child=%1 root=%2")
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
        setNotice(QObject::tr("自动滚动中：每步 %1 格，等画面稳定后再走下一步")
                    .arg(kAutoNotches));
        scheduleAutoScroll(300);
    } else {
        m_autoTimer->stop();
        setNotice(QObject::tr("手动滚动：在选区里滚轮，软件自动识别并拼接"));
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
        m_tickTimer->start();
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
    AiLog::info(QStringLiteral("scroll: ignore top=%1 bottom=%2")
                  .arg(m_ignoreTop)
                  .arg(m_ignoreBottom));
    setNotice(QObject::tr("已忽略顶部 %1 行、底部 %2 行")
                .arg(m_ignoreTop)
                .arg(m_ignoreBottom));
}

MatchParams ScrollSession::matcherParams() const
{
    MatchParams params;
    params.ignoreTop = m_ignoreTop;
    params.ignoreBottom = m_ignoreBottom;
    params.minOverlapPx = qMax(40, m_region.physical.height() / 16);
    return params;
}

void ScrollSession::onTick()
{
    if (m_state != State::Running || m_jobBusy) {
        return;
    }
    QImage frame = grabRegion(m_region);
    if (frame.isNull()) {
        setNotice(QObject::tr("采集失败：选区可能被移出桌面或被锁定"));
        setState(State::Paused);
        return;
    }
    if (m_lastRaw.isNull()) {
        m_lastRaw = frame;
        return;
    }
    const qreal delta = frameDifference(m_lastRaw, frame);
    m_lastRaw = frame;
    if (delta > kNewContentDelta) {
        // Still moving (or animating): never sample here. Sampling mid-scroll is
        // what produces half-drawn rows at the seam.
        m_stableTicks = 0;
        setNotice(QObject::tr("画面正在滚动…"));
        return;
    }
    if (++m_stableTicks < kStableTicks) {
        return;
    }
    if (m_lastCompared.isNull()) {
        m_lastCompared = frame;
        return;
    }
    if (frameDifference(m_lastCompared, frame) < kNewContentDelta) {
        // Settled, but no new content since the last accepted frame. Nothing to
        // match, nothing to append; the auto loop counts this as a step when it
        // comes around again.
        maybeFinishOnLimit();
        return;
    }
    m_jobBusy = true;
    m_jobGeneration = m_generation;
    QThreadPool::globalInstance()->start(
      new MatchJob(m_lastCompared, frame, matcherParams(), m_generation, this));
}

void ScrollSession::handleMatchResult(quint64 generation,
                                      const MatchResult& result,
                                      const QImage& frame)
{
    if (generation != m_generation || m_state != State::Running) {
        return; // cancelled, finished or restarted while the job was running
    }
    m_jobBusy = false;
    AiLog::info(QStringLiteral("scroll: match %1 dy=%2 rows(ratio)=%3 residual=%4 "
                              "content=%5 bands=%6/%7 canvas=%8")
                  .arg(result.statusName())
                  .arg(result.dy)
                  .arg(result.rowMatchRatio, 0, 'f', 3)
                  .arg(result.residual, 0, 'f', 2)
                  .arg(result.contentResidual, 0, 'f', 2)
                  .arg(result.fixedBands.top)
                  .arg(result.fixedBands.bottom)
                  .arg(m_canvas != nullptr ? m_canvas->rows() : 0));

    // Set AISHOT_SCROLL_DUMP to keep the two frames of a refused match: the only
    // way to answer "what did the matcher actually see" without guessing.
    if (!result.matched() && result.status != MatchResult::NoChange &&
        qEnvironmentVariableIsSet("AISHOT_SCROLL_DUMP") && m_dumpsLeft > 0) {
        --m_dumpsLeft;
        const int index = 4 - m_dumpsLeft;
        m_lastCompared.save(QDir::tempPath() +
                            QStringLiteral("/aishot-scroll-prev-%1.png").arg(index));
        frame.save(QDir::tempPath() +
                   QStringLiteral("/aishot-scroll-next-%1.png").arg(index));
    }

    switch (result.status) {
        case MatchResult::Matched: {
            // Bands first, append second: the very first step is the one that
            // would otherwise append the fixed bar along with the new rows, and a
            // single duplicated bar in the middle of the picture is exactly what
            // the seam rules are supposed to prevent.
            adoptFirstMatchBands(result);
            int appended = 0;
            if (!appendFrame(frame, result.dy, &appended)) {
                return; // budget reached; requestFinish already ran
            }
            // The frame that was just consumed is the baseline for the next
            // comparison. Without this the same frame is matched again on the next
            // tick, found to be "one step further" than a baseline that never
            // moves, and appended a second time - a long screenshot that repeats
            // the same block until it hits the memory limit.
            m_lastCompared = frame;
            ++m_movesEverSeen;
            m_postedWithoutEffect = 0;
            m_inputFallbackUsed = false;
            m_reachedBottomNotified = false;
            // Fresh rows: the next auto step is not an idle one.
            m_idleSteps = 0;
            m_rowsAfterPost = -1;
            setNotice(QObject::tr("已拼接 %1，共 %2")
                        .arg(humanRows(appended), humanRows(m_canvas->rows())));
            emit contentGrown(m_canvas->view(), m_canvas->rows());
            maybeFinishOnLimit();
            if (m_mode == Mode::Auto) {
                scheduleAutoScroll(kAutoStepMs);
            }
            break;
        }
        case MatchResult::NoChange: {
            m_lastCompared = frame;
            if (m_mode == Mode::Auto) {
                // The verdict belongs to onAutoScroll: it knows whether a step was
                // actually attempted and whether it produced anything, whereas
                // "no change" here can also just mean the animation is still
                // settling.
                scheduleAutoScroll(kAutoStepMs);
            } else {
                maybeFinishOnLimit();
            }
            break;
        }
        case MatchResult::Backward:
            // Never append a block that is already in the picture: that is how a
            // long screenshot grows a duplicate. The stitched result is kept as it
            // is and the user is told what to do.
            if (m_mode == Mode::Auto) {
                m_autoTimer->stop();
                setMode(Mode::Manual);
            }
            setNotice(QObject::tr("检测到向上滚动（%1）：已忽略这次画面，请继续"
                                  "向下滚动")
                        .arg(result.detail));
            AiLog::warn(QStringLiteral("scroll: backward scroll refused: %1")
                          .arg(result.detail));
            break;
        case MatchResult::NoOverlap:
            setNotice(QObject::tr("滚动幅度过大，重叠不足：请小幅度滚动，本次画面"
                                  "已忽略"));
            AiLog::warn(QStringLiteral("scroll: overlap too small: %1")
                          .arg(result.detail));
            if (m_mode == Mode::Auto) {
                m_autoTimer->stop();
                setMode(Mode::Manual);
            }
            break;
        case MatchResult::NotConfident:
            setNotice(QObject::tr("画面无法可靠匹配（%1）：已保留已有内容，请稍后"
                                  "重试")
                        .arg(result.detail));
            AiLog::warn(QStringLiteral("scroll: match refused: %1")
                          .arg(result.detail));
            if (m_mode == Mode::Auto) {
                m_autoTimer->stop();
                setMode(Mode::Manual);
            }
            break;
        case MatchResult::Invalid:
        default:
            setNotice(QObject::tr("采集异常（%1），已暂停").arg(result.detail));
            setState(State::Paused);
            break;
    }
}

void ScrollSession::adoptFirstMatchBands(const MatchResult& result)
{
    if (m_bandsDetected || !result.matched()) {
        return;
    }
    // The bands arrive with the match: the matcher had both frames and the offset
    // it had just proved, which is the only moment the question "which rows did
    // not move" can be answered. Asking for it here would compare the new frame
    // with itself.
    const FixedBands bands = result.fixedBands;
    if (!bands.any()) {
        m_bandsDetected = true; // nothing sticky here; stop looking
        return;
    }
    m_bandsDetected = true;
    m_ignoreTop = bands.top;
    m_ignoreBottom = bands.bottom;
    if (m_window != nullptr) {
        m_window->setIgnoreBands(bands.top, bands.bottom);
    }
    setNotice(QObject::tr("检测到固定顶栏 %1 行、底栏 %2 行，拼接时已跳过；"
                          "可在控制条上调整")
                .arg(bands.top)
                .arg(bands.bottom));
    AiLog::info(QStringLiteral("scroll: sticky bands top=%1 bottom=%2")
                  .arg(bands.top)
                  .arg(bands.bottom));
}

bool ScrollSession::appendFrame(const QImage& frame, int dy, int* appendedRows)
{
    if (appendedRows != nullptr) {
        *appendedRows = 0;
    }
    if (m_canvas == nullptr || frame.isNull() || dy <= 0) {
        return false;
    }
    const int height = frame.height();
    // The frame is cut into three parts: the overlap with the picture so far, the
    // new rows, and the fixed bottom bar.
    //
    //   [0, height - bar - dy)   already in the picture
    //   [height - bar - dy,      new: exactly dy rows
    //    height - bar)
    //   [height - bar, height)   the bar, the same pixels every frame
    //
    // The bar has to be subtracted from the *start* of the new rows, not from
    // their count: subtracting it from the count drops a bar's worth of real
    // content at every seam (measured: seven bands missing between every pair of
    // strips, a visible gap of 84 rows).
    const int bar = qBound(0, m_ignoreBottom, height / 2);
    const int to = height - bar;
    const int from = qBound(0, to - dy, to);
    const int rowsToAppend = to - from;
    if (rowsToAppend <= 0) {
        return true; // nothing new that we are willing to keep
    }
    int writtenAt = 0;
    const int written = m_canvas->append(frame, from, rowsToAppend, &writtenAt);
    if (written < rowsToAppend) {
        setNotice(QObject::tr("已达到长图上限，已保留现有内容"));
        requestFinish();
        return false;
    }
    if (appendedRows != nullptr) {
        *appendedRows = written;
    }
    return true;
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
    if (m_jobBusy) {
        // A match is still running: give it time instead of counting a step the
        // content had no chance to react to.
        scheduleAutoScroll(kAutoStepMs / 2);
        return;
    }
    // Did the previous step produce anything? Asking the canvas rather than the
    // frame comparison matters: with nothing new there is no difference to match,
    // so no match result would ever arrive to report "no change". That is exactly
    // how the first version of this loop could scroll a page to its end and then
    // keep posting notches forever.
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
            // The mode switch has its own generic message, so the reason is set
            // *after* it: "fell back" is only useful together with "because".
            setMode(Mode::Manual);
            setNotice(QObject::tr("目标窗口没有响应滚动输入，已切到手动模式：请手动"
                                  "滚动，或点完成"));
        } else {
            m_reachedBottomNotified = true;
            setState(State::Paused);
            setNotice(QObject::tr("连续 %1 次没有新内容，可能已到达底部：可点完成，"
                                  "或向上滚回一些再继续")
                        .arg(kIdleStepsBeforePause));
        }
        return;
    }
    // Posting the message is not proof that the target scrolled; the tick loop
    // measures the picture instead. SendInput is only tried once posting has
    // twice produced nothing, because it moves the pointer.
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
    m_window->setPreview(m_canvas->view(), m_canvas->rows());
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
      m_canvas != nullptr ? m_canvas->view().copy() : QImage();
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
    m_lastRaw = QImage();
    m_lastCompared = QImage();
    m_firstFrame = QImage();
}

} // namespace scroll
