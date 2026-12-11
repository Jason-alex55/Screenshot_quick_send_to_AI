// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

// One scroll-capture session.
//
// Lifecycle: the capture overlay hands over a selection (its already-grabbed crop
// is the first frame, so nothing of ours can be baked into it), this class opens a
// small control bar next to the region and then keeps grabbing the same region
// while the content moves, appending only the rows it can prove are new.
//
// The three hard rules it enforces:
//   * one pixel scale - frames are always region.physical pixels, the stitched
//     image is never scaled, the preview is a separate downscaled copy;
//   * never append without evidence - a match that is not confident keeps the
//     current result and says why;
//   * never leave anything running - finish and cancel both stop the timers, drop
//     queued jobs by generation and delete the windows.

#include "scroll/scrollcapturer.h"

#include <QImage>
#include <QObject>
#include <QRect>
#include <QSize>
#include <QString>

class QTimer;

namespace scroll {

class ScrollRegionRing;
class ScrollWindow;
class StitchCanvas;
struct MatchParams;
struct MatchResult;

class ScrollSession : public QObject
{
    Q_OBJECT
public:
    enum class State
    {
        Idle,
        Running,  // grabbing, content may move
        Paused,   // every input ignored, picture kept
        Finished, // result handed over
        Cancelled // nothing kept
    };
    Q_ENUM(State)

    enum class Mode
    {
        Manual, // the user scrolls the target
        Auto    // we post wheel notches and measure the result
    };
    Q_ENUM(Mode)

    // What the capture overlay knows: the clean crop of the selection and where
    // that selection is on the desktop, in logical coordinates.
    struct Startup
    {
        QImage firstFrame;
        QRect logicalRect;
        QString origin;
    };

    // Creates and shows a session. Returns nullptr (after telling the user why)
    // when the selection cannot be captured as one region.
    static ScrollSession* start(const Startup& startup);

    ~ScrollSession() override;

    State state() const { return m_state; }
    Mode mode() const { return m_mode; }
    const CaptureRegion& region() const { return m_region; }
    int rows() const;
    QSize resultSize() const;
    const QString& lastNotice() const { return m_notice; }

    // Pixel budget for the stitched image (default 320 MB): reaching it ends the
    // session with everything captured so far instead of failing.
    void setMemoryBudget(qint64 bytes);

    // Internal: the matcher thread reports back through a queued invocation on
    // this object, carrying the generation it started with.
    void handleMatchResult(quint64 generation,
                           const MatchResult& result,
                           const QImage& frame);

public slots:
    void setMode(Mode mode);
    void togglePause();
    void requestFinish();
    void requestCancel();
    // Rows the user declared as fixed chrome, in region pixels. Applied to the
    // matcher and to what gets appended.
    void setIgnoreBands(int top, int bottom);

signals:
    void stateChanged(scroll::ScrollSession::State state);
    void modeChanged(scroll::ScrollSession::Mode mode);
    void noticeChanged(const QString& text);
    void contentGrown(const QImage& full, int totalRows);
    void finished(const QImage& result);
    void cancelled();

private slots:
    void onTick();
    void onAutoScroll();
    void onPreviewTick();

private:
    explicit ScrollSession(QObject* parent);

    bool begin(const Startup& startup);
    void setState(State state);
    void setNotice(const QString& text);
    void stopTimers();
    void adoptFirstMatchBands(const MatchResult& result);
    MatchParams matcherParams() const;
    bool appendFrame(const QImage& frame, int dy, int* appendedRows);
    void scheduleAutoScroll(int delayMs);
    void postScrollStep();
    void maybeFinishOnLimit();
    void tearDown(bool keepResult);
    void ensureWindow();

    CaptureRegion m_region;
    ScrollWindow* m_window{ nullptr };
    ScrollRegionRing* m_ring{ nullptr };
    StitchCanvas* m_canvas{ nullptr };
    QTimer* m_tickTimer{ nullptr };
    QTimer* m_autoTimer{ nullptr };
    QTimer* m_previewTimer{ nullptr };

    State m_state{ State::Idle };
    Mode m_mode{ Mode::Manual };
    QString m_notice;

    QImage m_firstFrame;    // the first capture of the region
    QImage m_lastRaw;       // last grab, for the stability test
    QImage m_lastCompared;  // frame the matcher last accepted
    int m_stableTicks{ 0 };
    bool m_jobBusy{ false };
    quint64 m_generation{ 0 };
    quint64 m_jobGeneration{ 0 };

    int m_ignoreTop{ 0 };
    int m_ignoreBottom{ 0 };
    bool m_bandsDetected{ false };
    int m_totalRows{ 0 };
    qint64 m_memoryBudget{ 320LL * 1024 * 1024 };

    // Auto scrolling bookkeeping, all of it to tell "reached the bottom" apart
    // from "this window never received our input".
    quintptr m_targetChild{ 0 };
    quintptr m_targetRoot{ 0 };
    // Auto scrolling bookkeeping: one "step" is one wheel post, and whether the
    // previous one produced a single new row is the only honest way to tell "the
    // content ended" from "this window never received the input".
    int m_idleSteps{ 0 };
    int m_rowsAfterPost{ -1 };
    int m_movesEverSeen{ 0 };
    int m_postedWithoutEffect{ 0 };
    bool m_inputFallbackUsed{ false };
    bool m_reachedBottomNotified{ false };
    int m_dumpsLeft{ 4 };
};

} // namespace scroll
