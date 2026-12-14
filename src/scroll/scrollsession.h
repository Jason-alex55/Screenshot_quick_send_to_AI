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
// Every grab is placed inside the picture as it is *now*, not against the grab
// before it. That single decision is what makes the session keep up with fast
// scrolling (a step of three screens is still placeable) and what makes scrolling
// back up work at all (the new rows go above the picture instead of being refused).
// Frames are cut while the content moves, so the picture grows as the user scrolls
// instead of after he stops.
//
// The hard rules it enforces:
//   * one pixel scale - frames are always region.physical pixels, the stitched
//     image is never scaled, the preview is a separate downscaled copy;
//   * never keep a row without evidence - a frame that cannot be placed leaves the
//     picture untouched and says why;
//   * never leave anything running - finish and cancel both stop the timers, drop
//     queued jobs by generation and delete the windows.

#include "scroll/scrollcapturer.h"
#include "scroll/scrollmatcher.h"

#include <QElapsedTimer>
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
    // session with everything captured so far instead of failing. Effective at the
    // start of a session; the canvas is sized once.
    void setMemoryBudget(qint64 bytes);

    // Internal: the matcher thread reports back through a queued invocation on
    // this object, carrying the generation it started with.
    void handleMatchResult(quint64 generation,
                           const CanvasMatchResult& result,
                           const QImage& frame);

public slots:
    void setMode(Mode mode);
    void togglePause();
    void requestFinish();
    void requestCancel();
    // Rows the user declared as fixed chrome, in region pixels. Applied to the
    // matcher and to what gets kept.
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
    void armTick();
    // Reads the fixed bars out of the pair of grabs that surround the frame being
    // placed: the only pair in which "identical at the same screen position while
    // the content moved" means something. Returns how many rows it cut from the top
    // of the picture, which the caller has to subtract from the anchor it is about
    // to use - the placement was computed against the picture as it was.
    int adoptBands(const QImage& frame);
    // Keeps the bars themselves, taken from one grab, so the result can carry them
    // once at each end. They are chrome the user expects to see, not something to
    // drop: the long picture is "this window, with its scrolling area made taller".
    void captureBars(const QImage& frame);
    // [top bar][content][bottom bar]. The picture itself never contains a bar - it is
    // the scrolling area only - because a bar left inside it would be duplicated at
    // every seam. Adding them back at the ends is what makes the result read like the
    // window instead of like a strip of page.
    QImage withBars(const QImage& content) const;
    MatchParams matcherParams() const;
    void scheduleAutoScroll(int delayMs);
    void postScrollStep();
    void maybeFinishOnLimit();
    void tearDown(bool keepResult);
    void ensureWindow();
    void failAndMaybeFallBack(const QString& reason);

    CaptureRegion m_region;
    ScrollWindow* m_window{ nullptr };
    ScrollRegionRing* m_ring{ nullptr };
    StitchCanvas* m_canvas{ nullptr };
    QTimer* m_tickTimer{ nullptr };
    QTimer* m_autoTimer{ nullptr };
    QTimer* m_previewTimer{ nullptr };
    QTimer* m_escapeTimer{ nullptr };

    State m_state{ State::Idle };
    Mode m_mode{ Mode::Manual };
    QString m_notice;

    QElapsedTimer m_tickClock; // trace only: how far apart the grabs really are
    QImage m_previousGrab; // last grab taken; "has the screen changed" is asked of it
    QImage m_reference;    // the grab before the one being placed: band evidence
    bool m_hasAnchor{ false };
    int m_lastAnchor{ 0 }; // picture row of the last placed frame, for the hint
    bool m_jobBusy{ false };
    quint64 m_generation{ 0 };
    quint64 m_jobGeneration{ 0 };

    int m_ignoreTop{ 0 };
    int m_ignoreBottom{ 0 };
    QImage m_topBar;    // rows of the fixed bar at the top, kept for the result
    QImage m_bottomBar; // same at the bottom
    bool m_bandsDetected{ false };
    int m_appendsDone{ 0 };
    int m_prependsDone{ 0 };
    int m_bandAttempts{ 0 };
    int m_idleTicks{ 0 };
    qint64 m_memoryBudget{ 320LL * 1024 * 1024 };

    // Auto scrolling bookkeeping, all of it to tell "reached the bottom" apart
    // from "this window never received our input".
    quintptr m_targetChild{ 0 };
    quintptr m_targetRoot{ 0 };
    int m_idleSteps{ 0 };
    int m_rowsAfterPost{ -1 };
    int m_movesEverSeen{ 0 };
    int m_postedWithoutEffect{ 0 };
    bool m_inputFallbackUsed{ false };
    bool m_reachedBottomNotified{ false };
    int m_dumpsLeft{ 4 };
};

} // namespace scroll
