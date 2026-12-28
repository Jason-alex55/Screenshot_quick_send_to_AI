// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

// Based on Lightscreen areadialog.h, Copyright 2017  Christian Kaiser
// <info@ckaiser.com.ar> released under the GNU GPL2
// <https://www.gnu.org/licenses/gpl-2.0.txt>

// Based on KDE's KSnapshot regiongrabber.cpp, revision 796531, Copyright 2007
// Luca Gugelmann <lucag@student.ethz.ch> released under the GNU LGPL
// <http://www.gnu.org/licenses/old-licenses/library.txt>

#pragma once

#include "ai/quickcommands.h"
#include "tools/capturecontext.h"
#include "tools/capturetool.h"
#include "utils/confighandler.h"
#include "widgets/capture/buttonhandler.h"
#include "widgets/capture/capturetoolbutton.h"
#include "widgets/capture/capturetoolobjects.h"
#include "widgets/capture/magnifierwidget.h"
#include "widgets/capture/selectionwidget.h"

#include <QMessageBox>
#include <QImage>
#include <QPointer>
#include <QTimer>
#include <QVariantAnimation>
#include <QUndoStack>
#include <QWidget>
#include <functional>

class QPaintEvent;
class QResizeEvent;
class QMouseEvent;
class QScreen;
class QShortcut;
class QNetworkAccessManager;
class QNetworkReply;
class ColorPicker;
class NotifierBox;
class HoverEventFilter;
class QuickAskBar;
namespace translate {
class InlineTranslator;
class OcrTextPanel;
}
#if !defined(DISABLE_UPDATE_CHECKER)
class UpdateNotificationWidget;
#endif
class UtilityPanel;
class SidePanelWidget;

class CaptureWidget : public QWidget
{
    Q_OBJECT

public:
    // reuseSnapshot / reuseScreen: pass the picture and screen of an overlay
    // that is being replaced (Alt+A while a capture is still on screen). The
    // old overlay still covers the desktop, so a fresh grab would photograph
    // it - and skipping the grab also removes the gap in which the desktop
    // shows through (the "screen flashes" report).
    explicit CaptureWidget(const CaptureRequest& req,
                           bool fullScreen = true,
                           QWidget* parent = nullptr,
                           const QPixmap& reuseSnapshot = QPixmap(),
                           QScreen* reuseScreen = nullptr);
    ~CaptureWidget();

    QPixmap pixmap();
    // The untouched full-screen grab the overlay was built from.
    QPixmap originalScreenshot() const;

    // True when this overlay covers the whole virtual desktop (every monitor in
    // one picture) instead of a single screen. An Alt+A replacement must reuse
    // the same mode: passing a screen for a global grab would move the overlay
    // onto that one monitor while the picture is desktop-sized.
    bool isFullDesktopCapture() const { return m_fullDesktop; }

    // Alt+A replaces an overlay: hand the old one over here instead of closing
    // it right away. It is closed from paintEvent() of this widget, i.e. only
    // once the replacement has actually painted its first frame - closing on a
    // timer instead raced with that paint, which is why the desktop flashed
    // "sometimes" depending on event ordering.
    void closeReplacedOverlayAfterFirstPaint(CaptureWidget* previous);

    // Marks this overlay as "being replaced by a newer one": it stays in front
    // (so the screen keeps showing a painted picture) until the replacement has
    // painted, and it must not paint the "lost focus" hint while doing so.
    void markReplaced();
    // True between show() and the first paintEvent. Used to postpone the
    // "grab the foreground" step: doing it earlier puts the still-empty window
    // on top of the overlay it replaces.
    bool waitingForFirstFrame() const;
    QImage editedSelectionImage() const;
    // Hand the current selection to the rope: save it, fly it up to the card it
    // becomes, then leave the overlay. The button never runs this when the rope
    // is switched off - it shows a hint instead.
    void hangSelectionOnRope();
    // Hands the current selection to a scroll-capture session (long screenshot).
    void startScrollCapture();

    void setCaptureToolObjects(const CaptureToolObjects& captureToolObjects);
#if !defined(DISABLE_UPDATE_CHECKER)
    void showAppUpdateNotification(const QString& appLatestVersion,
                                   const QString& appLatestUrl);
#endif

public slots:
    bool commitCurrentTool();
    void deleteToolWidgetOrClose();

signals:
    void colorChanged(const QColor& c);
    void toolSizeChanged(int size);
    void selectionCommitted(const QImage& image);
    // `selection` is the box the user picked, in global logical pixels: the AI
    // window is placed beside it. It has to travel with the signal - the cached
    // "last region" is only written when a capture completes, is stored in
    // device pixels, and is empty on the very first run, so it described a
    // previous selection (or none) instead of this one.
    void aiSearchRequested(const QImage& image, const QRect& selection,
                           const ai::Question& question);
    // The user picked an AI in the question box: make it the default.
    void aiDefaultProviderRequested(const QString& providerId);
    // AIShot: the user aborted with Escape. Emitted right before close() so
    // the owner can dismiss the AI chat window instead of restoring it.
    void captureCancelled();
    // Emitted once, right after the first frame has been painted.
    void firstFramePainted();
    // The cursor left the monitor this overlay covers (no selection started
    // yet): the owner must close this overlay and start a new capture on
    // `screen`. Moving the window instead would photograph its own dimming.
    void restartCaptureOnScreen(QScreen* screen);

private slots:
    void undo();
    void redo();
    void cancel();
    void togglePanel();
    void childEnter();
    void childLeave();

    void deleteCurrentTool();

    void setState(CaptureToolButton* b);
    void handleToolSignal(CaptureTool::Request r);
    void handleButtonLeftClick(CaptureToolButton* b);
    void handleButtonRightClick(CaptureToolButton* b);
    void setDrawColor(const QColor& c);
    void onToolSizeChanged(int size);
    void updateActiveLayer(int layer);
    void onMoveCaptureToolUp(int captureToolIndex);
    void onMoveCaptureToolDown(int captureToolIndex);
    void selectAll();
    void xywhTick();
    void onDisplayGridChanged(bool display);
    void onGridSizeChanged(int size);

    void startColorGrab();

public:
    void removeToolObject(int index = -1);
    void showxywh();

    // AIShot: Escape must leave the capture no matter which window currently
    // owns the keyboard. The Windows-level hook asks the widget first, so the
    // "really quit?" dialog keeps its own Escape handling.

    // AIShot: global Escape interception. Public only so the unattended
    // diagnostic can prove the hook fires without showing a fullscreen
    // capture; normal code paths call them from showEvent/closeEvent.
    void installEscapeHook();
    void removeEscapeHook();

protected:
    void showEvent(QShowEvent* event) override;
    void paintEvent(QPaintEvent* paintEvent) override;
    void mousePressEvent(QMouseEvent* mouseEvent) override;
    void mouseMoveEvent(QMouseEvent* mouseEvent) override;
    void mouseReleaseEvent(QMouseEvent* mouseEvent) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* keyEvent) override;
    void keyReleaseEvent(QKeyEvent* keyEvent) override;
    void wheelEvent(QWheelEvent* wheelEvent) override;
    void resizeEvent(QResizeEvent* resizeEvent) override;
    void moveEvent(QMoveEvent* moveEvent) override;
    void changeEvent(QEvent* changeEvent) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void releaseActiveTool();
    void pushObjectsStateToUndoStack();
    void uncheckActiveTool();
    int selectToolItemAtPos(const QPoint& pos);
    void showColorPicker(const QPoint& pos);
    bool startDrawObjectTool(const QPoint& pos);
    QPointer<CaptureTool> activeToolObject();
    void initContext(bool fullscreen, const CaptureRequest& req);
    void initPanel();
    void initSelection();
    // Launcher delayed capture: the overlay exports itself when the timer runs
    // out. Without a selection yet, the export happens the moment one settles.
    void startAutoAcceptTimer(int ms);
    void autoAcceptNow();
    void acceptAutomatically();
    void initShortcuts();
    void initButtons();
    void askAi(const ai::Question& question);

public:
    // Toolbar entries for one capture session from the stored button list:
    // before the one-time migration flag is set, newly added tools (scroll,
    // translate, OCR text) are inserted into legacy profiles; after that the
    // stored list is used verbatim, so unchecking a tool keeps it hidden.
    // `translateEnabled` mirrors the 翻译 settings master switch.
    static QVector<CaptureTool::Type> resolveToolbarEntries(
      const QVector<CaptureTool::Type>& stored,
      bool toolsMigrated,
      bool translateEnabled);

private:
    void initHelpMessage();
    void updateSizeIndicator();
    void updateCursor();
    void updateSelectionState();
    void updateTool(CaptureTool* tool);
    void updateLayersPanel();
    void pushToolToStack();
    void makeChild(QWidget* w);
    void restoreCircleCountState();

    QList<QShortcut*> newShortcut(const QKeySequence& key,
                                  QWidget* parent,
                                  const char* slot);

    void setToolSize(int size);

    // One overlay only ever covers one monitor. Until the user starts a
    // selection, the overlay follows the monitor under the cursor by asking the
    // owner for a completely new capture on that monitor (moving this window
    // there would re-grab it with its own dimming layer inside the picture).
    // Once a selection starts the capture is locked to that monitor.
    void startCursorScreenFollow();
    void stopCursorScreenFollow();
    void followCursorScreen();

    QRect extendedSelection() const;
    QRect extendedRect(const QRect& r) const;
    QRect paddedUpdateRect(const QRect& r) const;
    void drawErrorMessage(const QString& msg, QPainter* painter);
    void drawInactiveRegion(QPainter* painter);
    void drawToolsData(bool drawSelection = true);
    void drawObjectSelection();

    void processPixmapWithTool(QPixmap* pixmap, CaptureTool* tool);

    // In-place translation: OCR + local translation of the current selection,
    // drawn directly on top of the screenshot inside this overlay. Nothing
    // opens a separate window; copy / accept / save export the translated
    // pixels while the translation is shown.
    void startInlineTranslation(const QString& directionId);
    void resetInlineTranslation();
    // Plain OCR: recognises the selection and shows the copyable text in a
    // panel beside it. No translation, no image modification.
    void startOcrTextRecognition();
    void resetOcrPanel();
    void refreshActivity(const QString& notice = {});
    void displayActivity(const QString& text, bool busy);
    QImage translatedSelectionImage() const;

    CaptureTool* activeButtonTool() const;
    CaptureTool::Type activeButtonToolType() const;

    QPoint snapToGrid(const QPoint& point) const;

    ////////////////////////////////////////
    // Class members

    // Context information
    CaptureContext m_context;
    QScreen* m_selectedScreen = nullptr;
    // Polls the monitor under the cursor while the overlay is idle.
    QTimer* m_screenFollowTimer = nullptr;
    // Runs once for a launcher delayed capture (see startAutoAcceptTimer()).
    QTimer* m_autoAcceptTimer = nullptr;
    // The delay expired before the user had a selection: the next settled
    // selection is exported right away.
    bool m_autoAcceptPending = false;
    // Monitor seen on the previous tick; the restart happens only when two
    // ticks agree, so crossing the seam does not rebuild the overlay twice.
    QScreen* m_pendingFollowScreen = nullptr;
    // The grab covers every monitor (one virtual-desktop picture).
    bool m_fullDesktop = false;

    // Main ui color
    QColor m_uiColor;

    // Outside selection opacity
    int m_opacity;
    int m_toolSizeByKeyboard;

    // utility flags
    bool m_mouseIsClicked;
    bool m_newSelection;
    bool m_movingSelection;
    bool m_captureDone;
    bool m_previewEnabled;
    bool m_adjustmentButtonPressed;
    bool m_configError;
    bool m_configErrorResolved;
    bool m_aiSelectionCommitted = false;

    // Overlay this one replaces (Alt+A while a capture was on screen). Closed
    // after the first paintEvent so the desktop is never uncovered.
    QPointer<CaptureWidget> m_replacedOverlay;
    bool m_beingReplaced = false;
    bool m_savingToRope = false;
    bool m_firstFrameEmitted = false;
    qint64 m_createdMs = 0;
    qint64 m_shownMs = 0;

#if !defined(DISABLE_UPDATE_CHECKER)
    UpdateNotificationWidget* m_updateNotificationWidget;
#endif
    quint64 m_lastMouseWheel;
    QPointer<CaptureToolButton> m_sizeIndButton;
    // Last pressed button
    QPointer<CaptureToolButton> m_activeButton;
    QPointer<CaptureTool> m_activeTool;
    bool m_activeToolIsMoved;
    QPointer<QWidget> m_toolWidget;

    ButtonHandler* m_buttonHandler;
    QuickAskBar* m_quickAsk = nullptr;
    UtilityPanel* m_panel;
    SidePanelWidget* m_sidePanel;
    ColorPicker* m_colorPicker;
    ConfigHandler m_config;
    NotifierBox* m_notifierBox;
    HoverEventFilter* m_eventFilter;
    SelectionWidget* m_selection;
    MagnifierWidget* m_magnifier;
    QString m_helpMessage;

    SelectionWidget::SideType m_mouseOverHandle;

    QMap<CaptureTool::Type, CaptureTool*> m_tools;
    CaptureToolObjects m_captureToolObjects;
    CaptureToolObjects m_captureToolObjectsBackup;

    QPoint m_mousePressedPos;
    QPoint m_activeToolOffsetToMouseOnStart;

    // XYWH display position and timer
    bool m_xywhDisplay;
    QTimer m_xywhTimer;

    QUndoStack m_undoStack;

    bool m_existingObjectIsChanged;

    // For start moving after more than X offset
    QPoint m_startMovePos;
    bool m_startMove;

    // Right button pressed outside the selection: the shot is dropped on
    // release, so the release itself is still swallowed by the overlay.
    bool m_rightCancelPending{ false };

    // Grid
    bool m_displayGrid{ false };
    int m_gridSize{ 10 };

    bool m_clipboardWorkaroundDone{ false };

    // Inline translation state (see startInlineTranslation()).
    translate::InlineTranslator* m_translate{ nullptr };
    QRect m_translateSelection; // selection that m_translate was started on, device px
    QRectF m_translateTarget;   // the same selection in widget-logical pixels
    QVariantAnimation m_translationReveal;
    QTimer m_activityDelay;
    QTimer m_noticeTimer;
    bool m_activityStarted = false;
    QTimer* m_autoTranslateTimer{ nullptr };

    // OCR text panel state (see startOcrTextRecognition()).
    translate::OcrTextPanel* m_ocrPanel{ nullptr };
    quint64 m_ocrPanelRequest{ 0 };
    QRect m_ocrPanelSelection; // selection the panel currently describes
};
