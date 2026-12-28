// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

// Based on Lightscreen areadialog.cpp, Copyright 2017  Christian Kaiser
// <info@ckaiser.com.ar> released under the GNU GPL2
// <https://www.gnu.org/licenses/gpl-2.0.txt>

// Based on KDE's KSnapshot regiongrabber.cpp, revision 796531, Copyright 2007
// Luca Gugelmann <lucag@student.ethz.ch> released under the GNU LGPL
// <http://www.gnu.org/licenses/old-licenses/library.txt>

#include "capturewidget.h"
#include "quickaskbar.h"
#include "utils/uitheme.h"
#include "ai/ailogging.h"
#include "config/cacheutils.h"
#include "config/generalconf.h"
#include "core/flameshot.h"
#include "core/qguiappcurrentscreen.h"
#include "rope/ropestore.h"
#include "rope/ropewindow.h"
#include "scroll/scrollsession.h"
#include "tools/scroll/scrolltool.h"
#include "tools/ocr/ocrtool.h"
#include "tools/translate/translatetool.h"
#include "translate/inlinetranslator.h"
#include "translate/ocrtextpanel.h"
#include "translate/translateservice.h"
#include "tools/copy/copytool.h"
#include "utils/abstractlogger.h"
#include "utils/screengrabber.h"
#include "utils/screenshotsaver.h"
#include "widgets/capture/colorpicker.h"
#include "widgets/capture/hovereventfilter.h"
#include "widgets/capture/modificationcommand.h"
#include "widgets/capture/notifierbox.h"
#include "widgets/capture/overlaymessage.h"
#include "widgets/draggablewidgetmaker.h"
#include "widgets/orientablepushbutton.h"
#include "widgets/panel/sidepanelwidget.h"
#include "widgets/panel/utilitypanel.h"

#include <QApplication>
#include <QCheckBox>
#include <QDateTime>
#include <QFontMetrics>
#include <QHash>
#include <QMessageBox>
#include <QMetaMethod>
#include <QPaintEvent>
#include <QCursor>
#include <QPainter>
#include <QScreen>
#include <QShortcut>
#include <QShowEvent>
#include <QWindow>

#if defined(Q_OS_WIN)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#if !defined(DISABLE_UPDATE_CHECKER)
#include "widgets/updatenotificationwidget.h"
#endif

#define MOUSE_DISTANCE_TO_START_MOVING 3

auto const MOUSE_WHEEL_TRESHOLD = 60;

#if defined(Q_OS_WIN)
// AIShot: Escape escape-hatch.
//
// Rationale (measured 2026-11-08): relying on Qt's QShortcut is not enough.
// The capture is a Qt widget, so its shortcut only fires while ITS window owns
// keyboard focus. The AI chat window stays WS_VISIBLE off-screen (it must, see
// src/ai/docs/INVARIANTS.md) and its embedded WebView2 child HWND keeps Win32
// keyboard focus; in those runs not a single Qt key event reached the capture,
// so Escape looked completely dead.
//
// A WH_KEYBOARD_LL hook does not care who owns focus: it sees the keystroke
// before it is dispatched anywhere. It is installed only while a capture is on
// screen and removed the moment it closes, so it never affects normal use.
namespace {
QPointer<CaptureWidget> g_escapeTarget;
HHOOK g_escapeHook = nullptr;

LRESULT CALLBACK escapeHookProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION && g_escapeTarget &&
        (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
        const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if (info && info->vkCode == VK_ESCAPE) {
            CaptureWidget* target = g_escapeTarget.data();
            // Only the quick question's own popups consume Escape first.
            auto* popup = QApplication::activePopupWidget();
            if (!popup) {
                popup = QApplication::activeModalWidget();
            }
            for (auto* owner = popup; owner; owner = owner->parentWidget()) {
                if (qobject_cast<QuickAskBar*>(owner)) {
                    return CallNextHookEx(g_escapeHook, code, wParam, lParam);
                }
            }
            // debug level: only written with AISHOT_AI_DEBUG=1, used by the
            // unattended hook test to prove the hook really fires.
            AiLog::debug(QStringLiteral(
                           "Escape hook: observed VK_ESCAPE (visible=%1)")
                           .arg(target && target->isVisible() ? "true"
                                                             : "false"));
            if (target && target->isVisible()) {
                AiLog::info(QStringLiteral(
                  "Escape hook: VK_ESCAPE -> leaving the capture"));
                QMetaObject::invokeMethod(
                  target, "deleteToolWidgetOrClose", Qt::QueuedConnection);
                return 1; // swallow: the capture owns the keyboard
            }
        }
    }
    return CallNextHookEx(g_escapeHook, code, wParam, lParam);
}
} // namespace
#endif

// CaptureWidget is the main component used to capture the screen. It contains
// an area of selection with its respective buttons.

// enableSaveWindow

CaptureWidget::CaptureWidget(const CaptureRequest& req,
                             bool fullScreen,
                             QWidget* parent,
                             const QPixmap& reuseSnapshot,
                             QScreen* reuseScreen)
  : QWidget(parent)
  , m_toolSizeByKeyboard(0)
  , m_mouseIsClicked(false)
  , m_captureDone(false)
  , m_previewEnabled(true)
  , m_adjustmentButtonPressed(false)
  , m_configError(false)
  , m_configErrorResolved(false)
#if !defined(DISABLE_UPDATE_CHECKER)
  , m_updateNotificationWidget(nullptr)
#endif
  , m_lastMouseWheel(0)
  , m_activeButton(nullptr)
  , m_activeTool(nullptr)
  , m_activeToolIsMoved(false)
  , m_toolWidget(nullptr)
  , m_panel(nullptr)
  , m_sidePanel(nullptr)
  , m_colorPicker(nullptr)
  , m_selection(nullptr)
  , m_magnifier(nullptr)
  , m_xywhDisplay(false)
  , m_existingObjectIsChanged(false)
  , m_startMove(false)
  , m_clipboardWorkaroundDone(false)

{
    // Fixed instead of configurable: the old "Undo limit" spin box was removed
    // from the settings window (2026-11-17). The key stays registered in the
    // config schema so existing ini files do not turn into an error state.
    m_undoStack.setUndoLimit(100);
    m_context.circleCount = 1;
    m_createdMs = QDateTime::currentMSecsSinceEpoch();

    // Base config of the widget
    m_eventFilter = new HoverEventFilter(this);
    connect(m_eventFilter,
            &HoverEventFilter::hoverIn,
            this,
            &CaptureWidget::childEnter);
    connect(m_eventFilter,
            &HoverEventFilter::hoverOut,
            this,
            &CaptureWidget::childLeave);
    connect(&m_xywhTimer, &QTimer::timeout, this, &CaptureWidget::xywhTick);
    // else xywhTick keeps triggering when not needed
    m_xywhTimer.setSingleShot(true);
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_QuitOnClose, false);
    m_opacity = m_config.contrastOpacity();
    m_uiColor = m_config.uiColor();
    setMouseTracking(true);
    initContext(fullScreen, req);

#if defined(Q_OS_WIN)
    // Windows: the overlay covers a single monitor and follows the cursor
    // until a selection starts (see followCursorScreen()). An explicit
    // --screen request is a user decision, so following stays off there - and
    // with one monitor there is nothing to follow.
    if (fullScreen && !req.hasSelectedMonitor() &&
        QGuiApplication::screens().size() > 1) {
        m_screenFollowTimer = new QTimer(this);
        m_screenFollowTimer->setInterval(120);
        connect(m_screenFollowTimer,
                &QTimer::timeout,
                this,
                &CaptureWidget::followCursorScreen);
    }
#endif

    ScreenGrabber grabber;
    QScreen* selectedScreen = nullptr;

#if (defined(Q_OS_WIN) || defined(Q_OS_MACOS))
    // Top left of the whole set of screens
    QPoint topLeft(0, 0);
#endif
    if (fullScreen) {
        bool ok = true;
        int preSelectedMonitor;
        if (req.hasSelectedMonitor()) {
            preSelectedMonitor = req.selectedMonitor();
        } else {
            preSelectedMonitor = -1;
        }
        if (reuseSnapshot.isNull()) {
            m_context.screenshot =
              grabber.grabEntireDesktop(ok, preSelectedMonitor);
            if (!ok) {
                // Error already logged in ScreenGrabber
                this->close();
            }
            selectedScreen = grabber.getSelectedScreen();
        } else {
            // Replacing an overlay that is still on screen: reuse its grab.
            // A fresh grab would photograph the old overlay (it covers every
            // pixel), and skipping it also closes the visible gap between the
            // two overlays.
            m_context.screenshot = reuseSnapshot;
            // A null reuseScreen means the replaced overlay covered the whole
            // virtual desktop; it must not be narrowed to one monitor here.
            selectedScreen = reuseScreen;
            AiLog::info(
              QStringLiteral("capture: reusing the previous grab (%1x%2), no "
                             "re-grab")
                .arg(reuseSnapshot.width())
                .arg(reuseSnapshot.height()));
        }
        m_context.origScreenshot = m_context.screenshot;
        // No screen selected == the grab spans every monitor.
        m_fullDesktop = (selectedScreen == nullptr);


#if defined(Q_OS_WIN)
#if !defined(FLAMESHOT_DEBUG_CAPTURE)
        setWindowFlags(Qt::WindowStaysOnTopHint | Qt::FramelessWindowHint |
                       Qt::SubWindow // Hides the taskbar icon
        );
#endif
        // Position the window at the selected screen's position
        // (or the topLeft of all screens if no specific screen was selected)
        if (selectedScreen) {
            move(selectedScreen->geometry().topLeft());
        } else {
            for (QScreen* const screen : QGuiApplication::screens()) {
                QPoint topLeftScreen = screen->geometry().topLeft();

                if (topLeftScreen.x() < topLeft.x()) {
                    topLeft.setX(topLeftScreen.x());
                }
                if (topLeftScreen.y() < topLeft.y()) {
                    topLeft.setY(topLeftScreen.y());
                }
            }
            move(topLeft);
        }
        // On Windows, account for DPR when sizing the window
        QSize windowSize = pixmap().size();
        if (pixmap().devicePixelRatio() > 1.0) {
            windowSize = QSize(pixmap().width() / pixmap().devicePixelRatio(),
                               pixmap().height() / pixmap().devicePixelRatio());
        }
        resize(windowSize);

        if (selectedScreen != nullptr && windowHandle()) {
            windowHandle()->setScreen(selectedScreen);
        }
        // The follow loop compares the cursor's monitor against this one. It
        // must be set here too: leaving it null made every tick look like a
        // monitor change, so the overlay re-grabbed itself every 120 ms and the
        // dimming layer was baked into the picture over and over.
        m_selectedScreen = selectedScreen;
#elif defined(Q_OS_MACOS)
        if (!ConfigHandler().useNativeFullscreen()) {
            setWindowFlags(Qt::WindowStaysOnTopHint | Qt::FramelessWindowHint |
                           Qt::Tool);
        }
        QScreen* currentScreen = QGuiAppCurrentScreen().currentScreen();
        move(currentScreen->geometry().x(), currentScreen->geometry().y());
        resize(currentScreen->size());
// LINUX
#else
// Call cmake with -DFLAMESHOT_DEBUG_CAPTURE=ON to enable easier debugging
#if !defined(FLAMESHOT_DEBUG_CAPTURE)
        if (DesktopInfo().waylandDetected()) {
            setWindowFlags(Qt::BypassWindowManagerHint |
                           Qt::WindowStaysOnTopHint | Qt::FramelessWindowHint |
                           Qt::Tool);
        } else {
            // Note: Qt::BypassWindowManagerHint is removed to fix x11 gnome
            // crash. It's needed on Cosmic
            setWindowFlags(Qt::WindowStaysOnTopHint | Qt::FramelessWindowHint |
                           Qt::Tool);
        }
#endif

        // Always display on the selected screen (not spanning entire desktop)
        if (selectedScreen == nullptr) {
            selectedScreen = QGuiApplication::primaryScreen();
        }
        QRect screenGeom = selectedScreen->geometry();
        move(screenGeom.topLeft());
        resize(screenGeom.size());

        if (selectedScreen != nullptr && windowHandle()) {
            windowHandle()->setScreen(selectedScreen);
        }
        m_selectedScreen = selectedScreen;
#endif
    }

    QVector<QRect> areas;
    if (m_context.fullscreen) {
        if (m_fullDesktop) {
            // One overlay for every monitor: buttons may be placed anywhere in
            // the overlay, not just inside a single screen's rectangle.
            areas.append(rect());
        } else {
            // Always display on a single screen, normalized to (0, 0)
            QScreen* screenForAreas = selectedScreen;
            if (!screenForAreas) {
                screenForAreas = QGuiAppCurrentScreen().currentScreen();
            }
            if (!screenForAreas) {
                screenForAreas = QGuiApplication::primaryScreen();
            }
            QRect r = screenForAreas ? screenForAreas->geometry() : QRect();
            r.moveTo(0, 0);
            areas.append(r);
        }
    } else {
        areas.append(rect());
    }

    m_buttonHandler = new ButtonHandler(this);
    m_buttonHandler->updateScreenRegions(areas);
    m_buttonHandler->hide();

    initButtons();
    initSelection(); // button handler must be initialized before
    initShortcuts(); // must be called after initSelection
    // init magnify
    if (m_config.showMagnifier()) {
        m_magnifier = new MagnifierWidget(
          m_context.screenshot, m_uiColor, m_config.squareMagnifier(), this);
    }

    // Init color picker
    m_colorPicker = new ColorPicker(this);
    // Init notification widget
    m_notifierBox = new NotifierBox(this);
    initPanel();

    // In-place translation: the controller runs OCR + translation on worker
    // threads; this widget paints its overlay right on the selection.
    m_activityDelay.setSingleShot(true);
    m_noticeTimer.setSingleShot(true);
    connect(&m_activityDelay, &QTimer::timeout, this, [this] {
        m_activityStarted = true;
        refreshActivity();
    });
    connect(&m_noticeTimer, &QTimer::timeout, this, [this] { refreshActivity(); });
    m_translate = new translate::InlineTranslator(this);
    connect(m_translate, &translate::InlineTranslator::statusChanged, this, [this] {
        using State = translate::InlineTranslator::State;
        if (m_translateSelection.isEmpty()) {
            return;
        }
        QString notice;
        if (m_translate->state() == State::Failed) {
            notice = m_translate->status();
        } else if (m_translate->state() == State::Done && !m_translate->hasResult()) {
            notice = m_translate->hasOcr() ? tr("没有需要翻译的文字") : tr("没有识别到文字");
        }
        refreshActivity(notice);
    });
    connect(&m_translationReveal, &QVariantAnimation::valueChanged, this,
            [this] { update(m_translateTarget.toAlignedRect()); });
    connect(m_translate, &translate::InlineTranslator::stateChanged, this, [this] {
        m_translationReveal.stop();
        if (m_translate->showTranslation() && m_translate->hasResult())
            UiTheme::transition(m_translationReveal, 0., 1., 165);
        update();
    });

    // Plain OCR side panel: clicking the 文字识别 button recognises the
    // selection and shows the text in a read-only box on the right side so the
    // user can select it or copy it with one click. The panel lives inside
    // this overlay; nothing opens a separate window.
    m_ocrPanel = new translate::OcrTextPanel(this);
    connect(m_ocrPanel, &translate::OcrTextPanel::closeRequested, this, [this]() {
        resetOcrPanel();
    });
    connect(translate::TranslateService::instance(),
            &translate::TranslateService::ocrFinished,
            this,
            [this](quint64 requestId, const translate::OcrResult& result) {
                if (requestId == 0 || requestId != m_ocrPanelRequest ||
                    m_ocrPanel == nullptr) {
                    return; // stale answer or a request from the translator
                }
                m_ocrPanelRequest = 0;
                refreshActivity();
                const QRect anchor = m_selection != nullptr
                                       ? m_selection->geometry().normalized()
                                       : QRect();
                if (!result.ok) {
                    m_ocrPanel->showError(result.error, anchor);
                    AiLog::warn(QStringLiteral("ocr-panel: recognition failed: %1")
                                  .arg(result.error));
                    return;
                }
                const QString text = result.plainText();
                if (text.trimmed().isEmpty()) {
                    m_ocrPanel->showEmpty(anchor);
                } else {
                    m_ocrPanel->showText(text, result.lines.size(), anchor);
                }
                AiLog::info(QStringLiteral("ocr-panel: %1 lines in %2 ms "
                                           "(prep %3 det %4 rec %5)")
                              .arg(result.lines.size())
                              .arg(result.ocrMs)
                              .arg(result.preprocessMs)
                              .arg(result.detectMs)
                              .arg(result.recognizeMs));
            });

    // Optional: translate automatically once the selection settles, so the
    // translation appears on the screenshot without pressing the button.
    m_autoTranslateTimer = new QTimer(this);
    m_autoTranslateTimer->setSingleShot(true);
    m_autoTranslateTimer->setInterval(280);
    connect(m_autoTranslateTimer, &QTimer::timeout, this, [this]() {
        if (!ConfigHandler().translateAutoAfterCapture() || m_selection == nullptr ||
            m_selection->geometry().isEmpty() || m_translate == nullptr ||
            m_translate->isBusy()) {
            return;
        }
        if (m_translate->hasResult() && m_translateSelection == m_context.selection) {
            return; // already translated this selection
        }
        startInlineTranslation(ConfigHandler().translateTargetDirection());
    });

    // TODO: Make it more clear why this has moved. In Qt6 some timing related
    // to constructors / connect signals has changed so if initPanel is called
    // after the connect a SEGFAULT occurs
    connect(m_colorPicker,
            &ColorPicker::colorSelected,
            this,
            [this](const QColor& c) {
                m_context.mousePos = mapFromGlobal(QCursor::pos());
                setDrawColor(c);
            });
    m_colorPicker->hide();

    // Init tool size sigslots
    connect(this,
            &CaptureWidget::toolSizeChanged,
            this,
            &CaptureWidget::onToolSizeChanged);

    m_notifierBox->hide();
    connect(m_notifierBox, &NotifierBox::hidden, this, [this]() {
        // Show cursor if it was hidden while adjusting tool size
        updateCursor();
        m_toolSizeByKeyboard = 0;
        onToolSizeChanged(m_context.toolSize);
    });

    m_config.checkAndHandleError();
    if (m_config.hasError()) {
        m_configError = true;
    }
    connect(
      ConfigHandler::getInstance(), &ConfigHandler::error, this, [=, this]() {
          m_configError = true;
          m_configErrorResolved = false;
          OverlayMessage::instance()->update();
      });
    connect(ConfigHandler::getInstance(),
            &ConfigHandler::errorResolved,
            this,
            [=, this]() {
                m_configError = false;
                m_configErrorResolved = true;
                OverlayMessage::instance()->update();
            });

    // OverlayMessage is a child widget, so use widget-local coordinates
    // In fullscreen mode, use the normalized area; otherwise use widget rect
    QRect overlayArea =
      m_context.fullscreen && !areas.isEmpty() ? areas.first() : rect();
    OverlayMessage::init(this, overlayArea);

    if (m_config.showHelp()) {
        initHelpMessage();
        // A supplied initial selection already has its toolbar and editor.
        if (m_context.request.initialSelection().isNull()) {
            OverlayMessage::push(m_helpMessage);
        }
    }

    updateCursor();
}

CaptureWidget::~CaptureWidget()
{
    // AIShot: never leave a global keyboard hook behind.
    removeEscapeHook();
#if defined(Q_OS_MACOS)
    for (QWidget* widget : qApp->topLevelWidgets()) {
        QString className(widget->metaObject()->className());
        if (0 ==
            className.compare(CaptureWidget::staticMetaObject.className())) {
            widget->showNormal();
            widget->hide();
            break;
        }
    }
#endif
    if (m_captureDone) {
        auto lastRegion = m_selection->geometry();
        const qreal scale = m_context.screenshot.devicePixelRatio();
        lastRegion.setTop(lastRegion.top() * scale);
        lastRegion.setBottom(lastRegion.bottom() * scale);
        lastRegion.setLeft(lastRegion.left() * scale);
        lastRegion.setRight(lastRegion.right() * scale);
        setLastRegion(lastRegion);
        QRect geometry(m_context.selection);
        geometry.setTopLeft(geometry.topLeft() + m_context.widgetOffset);
        Flameshot::instance()->exportCapture(
          pixmap(), geometry, m_context.request);
    } else {
        emit Flameshot::instance()->captureFailed();
    }
}

QVector<CaptureTool::Type> CaptureWidget::resolveToolbarEntries(
  const QVector<CaptureTool::Type>& stored,
  bool toolsMigrated,
  bool translateEnabled)
{
    QVector<CaptureTool::Type> entries = stored;
    if (!toolsMigrated) {
        // Legacy profile written before these tools existed: add each one once.
        scroll::ensureToolbarEntry(&entries);
        if (translateEnabled) {
            translate::ensureTranslationToolbarEntry(&entries);
        } else {
            entries.removeOne(CaptureTool::TYPE_TRANSLATE);
        }
        ocr::ensureOcrToolbarEntry(&entries);
    } else if (!translateEnabled) {
        // Master switch off in 设置 → 翻译 still hides the translate button.
        entries.removeOne(CaptureTool::TYPE_TRANSLATE);
    }
    return entries;
}

void CaptureWidget::initButtons()
{
    auto allButtonTypes = CaptureToolButton::getIterableButtonTypes();
    const bool toolsMigrated = m_config.toolbarToolsMigrated();
    auto visibleButtonTypes = resolveToolbarEntries(
      m_config.buttons().toVector(),
      toolsMigrated,
      m_config.translateShowButton())
                                .toList();
    if (!toolsMigrated) {
        // Persist the migrated list and the marker so a later uncheck in the
        // customise page is not overridden by the legacy insertion again.
        m_config.setButtons(visibleButtonTypes);
        m_config.setToolbarToolsMigrated(true);
    }
    const auto requestTasks = m_context.request.tasks();
    if (requestTasks == CaptureRequest::PRINT_GEOMETRY) {
        // Only the geometry is printed, there is nothing to accept.
        allButtonTypes.removeOne(CaptureTool::TYPE_ACCEPT);
        visibleButtonTypes.removeOne(CaptureTool::TYPE_ACCEPT);
    } else if (requestTasks == CaptureRequest::NO_TASK) {
        // AIShot: a normal GUI capture keeps the ✓ button. Upstream removed it
        // here, so enabling "Accept" in the button-selection list had no visible
        // effect - the button was created and then dropped before layout. In
        // this mode the ✓ finishes the capture and puts it on the clipboard
        // (see AcceptTool::pressed).
        // Save / Copy / Pin stay available as well.
    } else {
        // Remove irrelevant buttons from both lists
        for (auto* buttonList : { &allButtonTypes, &visibleButtonTypes }) {
            buttonList->removeOne(CaptureTool::TYPE_SAVE);
            buttonList->removeOne(CaptureTool::TYPE_COPY);
#ifdef ENABLE_IMGUR
            buttonList->removeOne(CaptureTool::TYPE_IMAGEUPLOADER);
#endif
            buttonList->removeOne(CaptureTool::TYPE_OPEN_APP);
            buttonList->removeOne(CaptureTool::TYPE_PIN);
        }
    }
    QVector<CaptureToolButton*> vectorButtons;
    QHash<CaptureTool::Type, CaptureToolButton*> buttonByType;

    // Add all buttons but hide those that were disabled in the Interface config
    // This will allow keyboard shortcuts for those buttons to work
    for (CaptureTool::Type t : allButtonTypes) {
        auto* b = new CaptureToolButton(t, this);
        b->hide();
        // must be enabled for SelectionWidget's eventFilter to work correctly
        b->setAttribute(Qt::WA_NoMousePropagation);
        makeChild(b);

        switch (t) {
            case CaptureTool::TYPE_UNDO:
            case CaptureTool::TYPE_REDO:
                // nothing to do, just skip non-dynamic buttons with existing
                // hard coded slots
                break;
            default:
                // Set shortcuts for a tool
                QString shortcut =
                  ConfigHandler().shortcut(QVariant::fromValue(t).toString());
                if (!shortcut.isNull()) {
                    auto shortcuts = newShortcut(shortcut, this, nullptr);
                    for (auto* sc : shortcuts) {
                        connect(sc, &QShortcut::activated, this, [=, this]() {
                            setState(b);
                        });
                    }
                }
                break;
        }

        m_tools[t] = b->tool();

        connect(b->tool(),
                &CaptureTool::requestAction,
                this,
                &CaptureWidget::handleToolSignal);

        if (visibleButtonTypes.contains(t)) {
            connect(b,
                    &CaptureToolButton::pressedButtonLeftClick,
                    this,
                    &CaptureWidget::handleButtonLeftClick);

            if (b->tool()->isSelectable()) {
                connect(b,
                        &CaptureToolButton::pressedButtonRightClick,
                        this,
                        &CaptureWidget::handleButtonRightClick);
            }
        }
        buttonByType.insert(t, b);
    }

    // AIShot: lay the buttons out in the order chosen in "Button Selection"
    // instead of the hard-coded buttonTypeOrder. Buttons that are not enabled
    // are still created (hidden) above, so their shortcuts keep working.
    vectorButtons.clear();
    for (const CaptureTool::Type t : visibleButtonTypes) {
        auto* button = buttonByType.value(t, nullptr);
        if (button != nullptr && !vectorButtons.contains(button)) {
            vectorButtons << button;
            if (t == CaptureTool::TYPE_AISEARCH && m_context.fullscreen) {
                m_quickAsk = new QuickAskBar(this, m_buttonHandler);
                m_quickAsk->setBackdrop(m_context.origScreenshot);
                connect(m_quickAsk, &QuickAskBar::ask, this, &CaptureWidget::askAi);
                connect(m_quickAsk, &QuickAskBar::defaultProviderRequested, this,
                        &CaptureWidget::aiDefaultProviderRequested);
                // Keep commands reachable when the bar is disabled or has
                // no room beside a full-screen selection.
                button->setToolTip(button->toolTip() + QLatin1Char('\n') +
                                   tr("Right-click for quick commands"));
                connect(button, &CaptureToolButton::pressedButtonRightClick, this,
                        [this, button] { m_quickAsk->showCommands(button); });
            }
        }
    }
    m_buttonHandler->setButtons(vectorButtons, m_context.origScreenshot);
}

void CaptureWidget::askAi(const ai::Question& question)
{
    if (!m_selection || m_context.selection.isEmpty()) {
        return;
    }
    const QRect local = m_selection->geometry();
    const QRect anchor(mapToGlobal(local.topLeft()), local.size());
    emit aiSearchRequested(editedSelectionImage(), anchor, question);
}

void CaptureWidget::handleButtonRightClick(CaptureToolButton* b)
{
    if (!b) {
        return;
    }

    // if button already selected, do not deselect it on right click
    if (!m_activeButton || m_activeButton != b) {
        setState(b);
    }
    if (!m_panel->isVisible()) {
        m_panel->show();
    }
}

void CaptureWidget::handleButtonLeftClick(CaptureToolButton* b)
{
    if (!b) {
        return;
    }
    setState(b);
}

void CaptureWidget::xywhTick()
{
    m_xywhDisplay = false;
    update();
}

void CaptureWidget::onDisplayGridChanged(bool display)
{
    m_displayGrid = display;
    repaint();
}

void CaptureWidget::onGridSizeChanged(int size)
{
    m_gridSize = size;
    repaint();
}

void CaptureWidget::startColorGrab()
{
    if (m_sidePanel) {
        m_sidePanel->startColorGrab();
    }
}

void CaptureWidget::showxywh()
{
    m_xywhDisplay = true;
    update();
    int timeout = m_config.showSelectionGeometryHideTime();
    if (timeout != 0) {
        m_xywhTimer.start(timeout);
    }
}

void CaptureWidget::initHelpMessage()
{
    QList<QPair<QString, QString>> keyMap;
    keyMap << std::pair(tr("Mouse"), tr("Select screenshot area"));
    using CT = CaptureTool;
    for (auto toolType : { CT::TYPE_ACCEPT, CT::TYPE_SAVE, CT::TYPE_COPY }) {
        if (!m_tools.contains(toolType)) {
            continue;
        }
        auto* tool = m_tools[toolType];
        QString shortcut =
          ConfigHandler().shortcut(QVariant::fromValue(toolType).toString());
        shortcut.replace("Return", "Enter");
        if (!shortcut.isEmpty()) {
            keyMap << std::pair(shortcut, tool->description());
        }
    }
    keyMap << std::pair(tr("Mouse Wheel"), tr("Change tool size"));
    keyMap << std::pair(tr("Right Click"), tr("Show color picker"));
    keyMap << std::pair(ConfigHandler().shortcut("TYPE_TOGGLE_PANEL"),
                        tr("Open side panel"));
    keyMap << std::pair(tr("Esc"), tr("Exit"));

    m_helpMessage = OverlayMessage::compileFromKeyMap(keyMap);
}

QPixmap CaptureWidget::pixmap()
{
    // Export paths (accept, copy, save, pin) all come through here. While a
    // translation is shown they get the translated picture, with any drawn
    // annotations still underneath the translation layer.
    if (m_translate != nullptr && m_translate->showTranslation() &&
        m_translate->hasResult() && !m_translateSelection.isEmpty() &&
        m_translateSelection == m_context.selection) {
        QPixmap composed = QPixmap::fromImage(translatedSelectionImage());
        composed.setDevicePixelRatio(m_context.screenshot.devicePixelRatio());
        return composed;
    }
    return m_context.selectedScreenshotArea();
}

QImage CaptureWidget::translatedSelectionImage() const
{
    // Start from the current selection (which already has the user's drawing
    // tools baked in by drawToolsData()) and lay the translation over it.
    QImage base = m_context.selectedScreenshotArea().toImage();
    if (m_translate == nullptr || base.isNull()) {
        return base;
    }
    const translate::RenderModel& translatedModel = m_translate->model();
    if (translatedModel.imageSize != base.size()) {
        return base;
    }
    QPainter painter(&base);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    m_translate->paintOverlay(&painter, QRectF(0, 0, base.width(), base.height()));
    painter.end();
    return base;
}

void CaptureWidget::refreshActivity(const QString& notice)
{
    m_noticeTimer.stop();
    const bool busy = m_ocrPanelRequest || (m_translate && m_translate->isBusy());
    if (!busy) {
        m_activityDelay.stop();
        m_activityStarted = false;
        displayActivity(notice, false);
        if (!notice.isEmpty()) {
            m_noticeTimer.start(4200);
        }
        return;
    }
    // Avoid shifting controls for a cached result or a very short job.
    if (!m_activityStarted) {
        if (!m_activityDelay.isActive()) {
            m_activityDelay.start(140);
        }
        return;
    }
    if (m_ocrPanelRequest) {
        displayActivity(tr("正在识别文字"), true);
    } else if (m_translate->state() == translate::InlineTranslator::State::Recognizing) {
        displayActivity(tr("正在识别待翻译的文字"), true);
    } else {
        displayActivity(tr("正在翻译 %1 段文字").arg(m_translate->itemCount()), true);
    }
}

void CaptureWidget::displayActivity(const QString& text, bool busy)
{
    if (!m_buttonHandler->setActivity(text, busy) || !m_selection ||
        !m_buttonHandler->isVisible() || m_context.selection.isEmpty()) {
        return;
    }
    const auto selection = m_selection->geometry();
    m_buttonHandler->updatePosition(selection);
    if (m_quickAsk) {
        m_quickAsk->place(selection);
    }
}

void CaptureWidget::resetOcrPanel()
{
    m_ocrPanelRequest = 0;
    m_ocrPanelSelection = QRect();
    refreshActivity();
    if (m_ocrPanel != nullptr) {
        m_ocrPanel->hide();
    }
}

void CaptureWidget::startOcrTextRecognition()
{
    if (m_selection == nullptr || m_selection->geometry().isEmpty()) {
        OverlayMessage::push(tr("请先框选一块带文字的区域"));
        return;
    }
    if (m_ocrPanel == nullptr) {
        return;
    }
    m_autoTranslateTimer->stop();
    if ((m_ocrPanelRequest || m_ocrPanel->isVisible()) &&
        m_ocrPanelSelection == m_context.selection) {
        resetOcrPanel(); // clicking 文字识别 again closes the panel
        return;
    }
    m_ocrPanelSelection = m_context.selection;
    // OCR and translation share one request sequence across capture windows.
    m_ocrPanelRequest = translate::TranslateService::nextRequestId();
    m_ocrPanel->hide();
    refreshActivity();
    const QImage source = m_context.selectedScreenshotArea().toImage();
    AiLog::info(QStringLiteral("ocr-panel: requested for %1x%2 image")
                  .arg(source.width())
                  .arg(source.height()));
    translate::TranslateService::instance()->requestOcr(m_ocrPanelRequest, source);
}


void CaptureWidget::resetInlineTranslation()
{
    if (m_autoTranslateTimer != nullptr) {
        m_autoTranslateTimer->stop();
    }
    if (m_translate != nullptr) {
        m_translate->cancel();
    }
    m_translateSelection = QRect();
    m_translateTarget = QRectF();
    refreshActivity();
    update();
}

void CaptureWidget::startInlineTranslation(const QString& directionId)
{
    if (m_selection == nullptr || m_selection->geometry().isEmpty() ||
        m_translate == nullptr) {
        OverlayMessage::push(tr("请先框选一块带文字的区域"));
        return;
    }
    m_translateSelection = m_context.selection;
    m_translateTarget = QRectF(m_selection->geometry().normalized());
    // Raw selection pixels (without any translation already drawn on top).
    const QImage source = m_context.selectedScreenshotArea().toImage();
    m_translate->start(source, directionId);
    update();
}

QPixmap CaptureWidget::originalScreenshot() const
{
    return m_context.origScreenshot;
}

void CaptureWidget::markReplaced()
{
    m_beingReplaced = true;
    // A replaced overlay must not follow the cursor any more: it is about to be
    // closed, and jumping onto the new overlay's monitor would both look like a
    // glitch and get its dimmed frame into the new capture.
    stopCursorScreenFollow();
}

bool CaptureWidget::waitingForFirstFrame() const
{
    return !m_replacedOverlay.isNull();
}

void CaptureWidget::closeReplacedOverlayAfterFirstPaint(CaptureWidget* previous)
{
    if (previous == nullptr) {
        return;
    }
    m_replacedOverlay = previous;
    // Safety net: if the first paint never arrives (window fully occluded), the
    // old overlay must not stay on screen forever.
    QPointer<CaptureWidget> guard(previous);
    QTimer::singleShot(400, this, [this, guard]() {
        if (m_replacedOverlay.isNull()) {
            return;
        }
        m_replacedOverlay = nullptr;
        AiLog::warn(QStringLiteral(
          "capture: no first paint within 400 ms, closing the replaced "
          "overlay anyway"));
        if (guard) {
            guard->close();
        }
    });
}

void CaptureWidget::hangSelectionOnRope()
{
    if (m_savingToRope) {
        return;
    }
    const QImage image = editedSelectionImage();
    if (image.isNull()) {
        OverlayMessage::push(tr("请先框选一个区域"));
        return;
    }
    const QRect globalSelection(
      mapToGlobal(m_selection->geometry().topLeft()),
      m_selection->geometry().size());
    m_savingToRope = true;
    // Preserve the selected pixels and allow repainting during the write.
    // On failure the user can retry without taking a new screenshot.
    setEnabled(false);
    setCursor(Qt::BusyCursor);
    QPointer<CaptureWidget> capture(this);
    RopeStore::instance().addImageAsync(
      image, [capture, image, globalSelection](const QString& id) {
          if (!capture || !capture->isVisible() || capture->m_beingReplaced) {
              return;
          }
          capture->m_savingToRope = false;
          capture->setEnabled(true);
          capture->updateCursor();
          if (id.isEmpty()) {
              AiLog::warn(QStringLiteral("rope: could not save the capture"));
              OverlayMessage::push(tr("截图保存失败"));
              return;
          }
          // Preserve the capture lifecycle: notify before closing and only
          // start the flight once the overlay has left the screen.
          emit capture->captureCancelled();
          capture->close();
          RopeWindow::instance()->landNewShot(id, globalSelection, image);
      });
}

void CaptureWidget::startScrollCapture()
{
    if (m_selection == nullptr || m_selection->geometry().isEmpty()) {
        OverlayMessage::push(tr("请先框选一个区域"));
        return;
    }
    const QRect local = m_selection->geometry();
    const QRect global(mapToGlobal(local.topLeft()), local.size());
    // Check the region while the overlay is still up. A selection that straddles
    // two screens cannot become one long picture (one session, one pixel scale),
    // and closing the overlay first would throw the user's selection away just to
    // tell them it was unusable.
    scroll::CaptureRegion region;
    QString error;
    if (!scroll::resolveRegion(global, &region, &error)) {
        OverlayMessage::push(error);
        return;
    }
    // The stitched picture is built from live grabs of that region, so nothing
    // drawn on this overlay can end up in it. The clean crop is only a fallback for
    // the very first frame, should the live grab fail.
    const QImage clean =
      m_context.origScreenshot.copy(m_context.selection).toImage();

    scroll::ScrollSession::Startup startup;
    startup.logicalRect = global;
    startup.firstFrame = clean;
    startup.origin = QStringLiteral("capture toolbar");

    // Leave the way every other one-shot capture does (captureCancelled() before
    // close() is the hard rule, §2.3), then let this overlay really disappear
    // before the first grab - otherwise the session would photograph it.
    emit captureCancelled();
    close();
    QTimer::singleShot(120, qApp, [startup]() {
        scroll::ScrollSession::start(startup);
    });
}

QImage CaptureWidget::editedSelectionImage() const
{
    if (m_translate != nullptr && m_translate->showTranslation() &&
        m_translate->hasResult() && !m_translateSelection.isEmpty() &&
        m_translateSelection == m_context.selection) {
        return translatedSelectionImage();
    }
    return m_context.selectedScreenshotArea().toImage();
}

// Finish whatever the current tool is doing, if there is a current active
// tool.
bool CaptureWidget::commitCurrentTool()
{
    if (m_activeTool) {
        processPixmapWithTool(&m_context.screenshot, m_activeTool);
        if (m_activeTool->isValid() && !m_activeTool->editMode() &&
            m_toolWidget) {
            pushToolToStack();
        }
        if (m_toolWidget) {
            m_toolWidget->update();
        }
        releaseActiveTool();
        return true;
    }
    return false;
}




void CaptureWidget::installEscapeHook()
{
#if defined(Q_OS_WIN)
    // Always claim the hook for the newest capture: when Alt+A replaces an
    // overlay, the old widget is still alive (and still owns the hook) while
    // the new one is being shown.
    g_escapeTarget = this;
    if (g_escapeHook) {
        return;
    }
    g_escapeHook = SetWindowsHookExW(
      WH_KEYBOARD_LL, escapeHookProc, GetModuleHandleW(nullptr), 0);
    if (g_escapeHook) {
        AiLog::info(QStringLiteral("Escape hook: installed"));
    } else {
        AiLog::warn(QStringLiteral("Escape hook: SetWindowsHookEx failed, err=%1")
                      .arg(static_cast<qulonglong>(GetLastError())));
        g_escapeTarget = nullptr;
    }
#endif
}

void CaptureWidget::removeEscapeHook()
{
#if defined(Q_OS_WIN)
    if (g_escapeTarget != this) {
        // A newer capture took the hook over; leaving it alone keeps Escape
        // working for that one (replacing an overlay closes the old widget
        // after the new one is already up).
        return;
    }
    if (g_escapeHook) {
        UnhookWindowsHookEx(g_escapeHook);
        g_escapeHook = nullptr;
        AiLog::info(QStringLiteral("Escape hook: removed"));
    }
    g_escapeTarget = nullptr;
#endif
}

void CaptureWidget::startCursorScreenFollow()
{
    if (m_screenFollowTimer != nullptr && !m_screenFollowTimer->isActive()) {
        m_screenFollowTimer->start();
    }
}

void CaptureWidget::stopCursorScreenFollow()
{
    if (m_screenFollowTimer != nullptr && m_screenFollowTimer->isActive()) {
        m_screenFollowTimer->stop();
    }
}

void CaptureWidget::followCursorScreen()
{
#if !defined(Q_OS_WIN)
    return;
#else
    if (!isVisible() || m_captureDone || m_mouseIsClicked || m_beingReplaced) {
        return;
    }
    // Following stops for good once there is something to keep: a selection or
    // a tool in progress.
    if (!m_context.selection.isEmpty() || m_activeTool != nullptr) {
        stopCursorScreenFollow();
        return;
    }
    QScreen* target = QGuiAppCurrentScreen().currentScreen();
    if (target == nullptr || target == m_selectedScreen) {
        m_pendingFollowScreen = nullptr;
        return;
    }
    // Confirm on the next tick before rebuilding: a single sample taken while
    // the pointer crosses the seam between two monitors must not close this
    // overlay and build a whole new one.
    if (target != m_pendingFollowScreen) {
        m_pendingFollowScreen = target;
        return;
    }
    // This overlay is never moved onto the other monitor, and it is never
    // re-grabbed in place: it keeps covering the old monitor, so every pixel it
    // paints from a fresh grab would contain its own dimming layer (the picture
    // went black, one layer per tick). The owner simply closes it and starts a
    // brand new capture where the cursor is.
    stopCursorScreenFollow();
    AiLog::info(
      QStringLiteral("capture: cursor moved to %1, restarting the capture there")
        .arg(target->name()));
    emit restartCaptureOnScreen(target);
#endif
}

void CaptureWidget::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    installEscapeHook();
    startCursorScreenFollow();
    if (isVisible()) {
        // Qt-level focus is still worth having (typing, tab order, tooltips).
        activateWindow();
        raise();
        setFocus(Qt::ActiveWindowFocusReason);
    }
    if (m_shownMs == 0) {
        m_shownMs = QDateTime::currentMSecsSinceEpoch();
    }
}

void CaptureWidget::deleteToolWidgetOrClose()
{
    // AIShot: Escape leaves the screenshot, whatever state the capture is in.
    // Flameshot decides what happens to the AI chat window: it goes away too
    // unless the pin is on or the AI window was never hidden for the shot
    // (see Flameshot::dismissOrKeepAiWindow()).
    //
    // READ FIRST: src/ai/docs/INVARIANTS.md (Escape contract).
    AiLog::info(QStringLiteral("Escape: leaving the capture"));

    // Emitted before close(): the destroyed() handler in Flameshot runs later
    // and would otherwise restore the parked chat window instead of closing it.
    emit captureCancelled();
    close();
}

void CaptureWidget::releaseActiveTool()
{
    if (m_activeTool) {
        if (m_activeTool->editMode()) {
            // Object shouldn't be deleted here because it is in the undo/redo
            // stack, just set current pointer to null
            m_activeTool->setEditMode(false);
            if (m_activeTool->isChanged()) {
                pushObjectsStateToUndoStack();
            }
        } else {
            delete m_activeTool;
        }
        m_activeTool = nullptr;
    }
    if (m_toolWidget) {
        m_toolWidget->hide();
        delete m_toolWidget;
        m_toolWidget = nullptr;
    }
}

void CaptureWidget::uncheckActiveTool()
{
    // uncheck active tool
    m_panel->setToolWidget(nullptr);
    m_activeButton->setToolActive(false);
    updateTool(activeButtonTool());
    m_activeButton = nullptr;
    releaseActiveTool();
    updateSelectionState();
    updateCursor();
}

void CaptureWidget::closeEvent(QCloseEvent* event)
{
    // AIShot: drop the global Escape hook as soon as the capture starts
    // closing, so it can never leak into normal use.
    removeEscapeHook();
    stopCursorScreenFollow();
    resetOcrPanel();
#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    /* GNOME copy problem workaround, copy
       operation seems to work only when there
       is a visible window to retrieve the
       data from. On GNOME, the GUI should
       handle the copy operation, not the
       daemon.
    */
    const bool copyRequested =
      (m_context.request.tasks() & CaptureRequest::COPY);

    if (m_captureDone && copyRequested) {
        DesktopInfo desktopInfo;
        const bool needGnomeWorkaround =
          desktopInfo.waylandDetected() &&
          desktopInfo.windowManager() == DesktopInfo::GNOME;

        if (needGnomeWorkaround && !m_clipboardWorkaroundDone) {
            event->ignore();
            m_clipboardWorkaroundDone = true;
            m_context.request.removeTask(CaptureRequest::COPY);
            AbstractLogger::info()
              << "GNOME Wayland detected; keeping capture window alive until "
                 "clipboard data is fetched.";
            saveToClipboardGnomeWorkaround(pixmap(), this);
            return;
        }
    }
#endif

    QWidget::closeEvent(event);
}

void CaptureWidget::paintEvent(QPaintEvent* paintEvent)
{
    Q_UNUSED(paintEvent)
    QPainter painter(this);
    if (!painter.isActive()) {
        return;
    }
    GeneralConf::xywh_position position =
      static_cast<GeneralConf::xywh_position>(m_config.showSelectionGeometry());
    /* QPainter::save and restore is somewhat costly so we try to guess
       if we need to do it here. What that means is that if you add
       anything to the paintEvent and want to save/restore you should
       add a test to the below if statement -- also if you change
       any of the conditions that current trigger it you'll need to change here,
       too
    */
    bool save = false;
    if (m_xywhDisplay ||                           // clause 1: xywh display
        m_displayGrid ||                           // clause 2: display grid
        (m_activeTool && m_mouseIsClicked) ||      // clause 3: tool/click
        (m_previewEnabled && activeButtonTool() && // clause 4: mouse preview
         m_activeButton->tool()->showMousePreview())) {
        painter.save();
        save = true;
    }
    painter.drawPixmap(0, 0, m_context.screenshot);
    if (m_selection && m_xywhDisplay) {
        const QRect& selection = m_selection->geometry().normalized();
        const QRect pixels = m_context.selection;
        const QString xy = QStringLiteral("%1 × %2 px   ·   %3, %4")
                             .arg(pixels.width()).arg(pixels.height())
                             .arg(pixels.x()).arg(pixels.y());
        const QFontMetrics fm = painter.fontMetrics();
        const QSize xybox(fm.horizontalAdvance(xy) + 20, fm.height() + 10);
        int x0, y0;

        switch (position) {
            case GeneralConf::xywh_top_left:
                x0 = selection.left();
                y0 = selection.top();
                break;
            case GeneralConf::xywh_bottom_left:
                x0 = selection.left();
                y0 = selection.bottom() - xybox.height();
                break;
            case GeneralConf::xywh_top_right:
                x0 = selection.right() - xybox.width();
                y0 = selection.top();
                break;
            case GeneralConf::xywh_bottom_right:
                x0 = selection.right() - xybox.width();
                y0 = selection.bottom() - xybox.height();
                break;
            case GeneralConf::xywh_center:
            default:
                x0 = selection.left() + (selection.width() - xybox.width()) / 2;
                y0 =
                  selection.top() + (selection.height() - xybox.height()) / 2;
        }

        // Inset from the handles, and keep small, edge-aligned selections readable.
        const QRect area = m_buttonHandler->screenArea(selection);
        const auto inset = [](int value, int room) { return qMin(value, qMax(0, room)); };
        if (position != GeneralConf::xywh_center) {
            x0 += (x0 == selection.left() ? 1 : -1) *
                  inset(9, selection.width() - xybox.width());
            y0 += (y0 == selection.top() ? 1 : -1) *
                  inset(9, selection.height() - xybox.height());
        }
        if (!area.isEmpty()) {
            x0 = qBound(area.left(), x0, qMax(area.left(), area.right() - xybox.width() + 1));
            y0 = qBound(area.top(), y0, qMax(area.top(), area.bottom() - xybox.height() + 1));
        }
        const QRect badge(QPoint(x0, y0), xybox);
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(QColor(17, 17, 20, 200));
        painter.setPen(QColor(255, 255, 255, 135));
        painter.drawRoundedRect(badge, badge.height() / 2., badge.height() / 2.);
        painter.setPen(Qt::white);
        painter.drawText(badge, Qt::AlignCenter, xy);
        painter.restore();
    }

    if (m_displayGrid) {
        QColor uicolor = ConfigHandler().uiColor();
        uicolor.setAlpha(100);
        painter.setPen(uicolor);
        painter.setBrush(QBrush(uicolor));

        const auto scale{ m_context.screenshot.devicePixelRatio() };
        auto topLeft = mapToGlobal(m_context.selection.topLeft() / scale);
        topLeft.rx() -= topLeft.x() % m_gridSize;
        topLeft.ry() -= topLeft.y() % m_gridSize;
        topLeft = mapFromGlobal(topLeft);

        const auto step{ m_gridSize / scale };
        const auto radius{ 1 * scale };

        for (int y = topLeft.y(); y < m_context.selection.bottom() / scale;
             y += step) {
            for (int x = topLeft.x(); x < m_context.selection.right() / scale;
                 x += step) {
                painter.drawEllipse(x, y, radius, radius);
            }
        }
    }

    if (m_activeTool && m_mouseIsClicked) {
        m_activeTool->process(painter, m_context.screenshot);
    } else if (m_previewEnabled && activeButtonTool() &&
               m_activeButton->tool()->showMousePreview()) {
        m_activeButton->tool()->paintMousePreview(painter, m_context);
    }
    if (save)
        painter.restore();
    // In-place translation: the screenshot underneath is untouched; patches
    // and vector translations are painted straight over the selection area.
    if (m_translate != nullptr && m_translate->showTranslation() &&
        m_translate->hasResult() && !m_translateTarget.isEmpty() &&
        m_selection != nullptr && m_selection->isVisible()) {
        painter.save();
        if (m_translationReveal.state() == QAbstractAnimation::Running)
            painter.setOpacity(m_translationReveal.currentValue().toReal());
        m_translate->paintOverlay(&painter, m_translateTarget);
        painter.restore();
    }
    // draw inactive region
    drawInactiveRegion(&painter);

    if (!m_beingReplaced && !isActiveWindow()) {
        drawErrorMessage(
          tr("AIShot has lost focus. Keyboard shortcuts won't "
             "work until you click somewhere."),
          &painter);
    } else if (m_configError) {
        drawErrorMessage(ConfigHandler().errorMessage(), &painter);
    } else if (m_configErrorResolved) {
        drawErrorMessage(tr("Configuration error resolved. Take another "
                            "screenshot to apply it."),
                         &painter);
    }

    // Alt+A replaced an overlay: this widget has now painted its first frame,
    // so the old overlay can go without the desktop showing through. Doing this
    // from a timer instead raced with the paint - that is why the flash only
    // happened "sometimes".
    if (!m_firstFrameEmitted) {
        m_firstFrameEmitted = true;
        // Direct connection on purpose: the receiver raises this window (and
        // takes the foreground) before the replaced overlay is closed below.
        emit firstFramePainted();
    }
    if (!m_replacedOverlay.isNull()) {
        QPointer<CaptureWidget> previous = m_replacedOverlay;
        m_replacedOverlay = nullptr;
        AiLog::info(QStringLiteral(
                      "capture: first frame painted %1 ms after creation (%2 ms "
                      "after show), closing the replaced overlay")
                      .arg(QDateTime::currentMSecsSinceEpoch() - m_createdMs)
                      .arg(m_shownMs == 0
                             ? -1
                             : QDateTime::currentMSecsSinceEpoch() -
                                 m_shownMs));
        QTimer::singleShot(0, this, [this, previous]() {
            raise();
            if (previous) {
                previous->close();
            }
        });
    }
}

void CaptureWidget::showColorPicker(const QPoint& pos)
{
    // Try to select new object if current pos out of active object
    auto toolItem = activeToolObject();
    if (!toolItem || (toolItem && !toolItem->boundingRect().contains(pos))) {
        selectToolItemAtPos(pos);
    }

    // save current state for undo/redo stack
    if (m_panel->activeLayerIndex() >= 0) {
        m_captureToolObjectsBackup = m_captureToolObjects;
    }

    // Call color picker
    m_colorPicker->move(pos.x() - m_colorPicker->width() / 2,
                        pos.y() - m_colorPicker->height() / 2);
    m_colorPicker->raise();
    m_colorPicker->show();
}

bool CaptureWidget::startDrawObjectTool(const QPoint& pos)
{
    if (activeButtonToolType() != CaptureTool::NONE &&
        activeButtonToolType() != CaptureTool::TYPE_MOVESELECTION) {
        if (commitCurrentTool()) {
            return false;
        }
        m_activeTool = m_activeButton->tool()->copy(this);

        connect(this,
                &CaptureWidget::colorChanged,
                m_activeTool,
                &CaptureTool::onColorChanged);
        connect(this,
                &CaptureWidget::toolSizeChanged,
                m_activeTool,
                &CaptureTool::onSizeChanged);
        connect(m_activeTool,
                &CaptureTool::requestAction,
                this,
                &CaptureWidget::handleToolSignal);

        m_context.mousePos = m_displayGrid ? snapToGrid(pos) : pos;
        m_activeTool->drawStart(m_context);

        return true;
    }
    return false;
}

void CaptureWidget::pushObjectsStateToUndoStack()
{
    m_undoStack.push(new ModificationCommand(
      this, m_captureToolObjects, m_captureToolObjectsBackup));
    m_captureToolObjectsBackup.clear();
}

int CaptureWidget::selectToolItemAtPos(const QPoint& pos)
{
    // Try to select existing tool, "-1" - no active tool
    int activeLayerIndex = -1;
    auto selectionMouseSide = m_selection->getMouseSide(pos);
    if (m_activeButton.isNull() &&
        m_captureToolObjects.captureToolObjects().size() > 0 &&
        (selectionMouseSide == SelectionWidget::NO_SIDE ||
         selectionMouseSide == SelectionWidget::CENTER)) {
        auto toolItem = activeToolObject();
        if (!toolItem ||
            (toolItem && !toolItem->boundingRect().contains(pos))) {
            activeLayerIndex = m_captureToolObjects.find(pos, size());
            int oldToolSize = m_context.toolSize;
            m_panel->setActiveLayer(activeLayerIndex);
            drawObjectSelection();
            if (oldToolSize != m_context.toolSize) {
                emit toolSizeChanged(m_context.toolSize);
            }
        }
    }
    return activeLayerIndex;
}

void CaptureWidget::mousePressEvent(QMouseEvent* e)
{
    // A selection is about to start: the overlay stays on this monitor from
    // now on, moving the mouse to the other screen must not teleport it.
    stopCursorScreenFollow();
    activateWindow();
    m_startMove = false;
    m_startMovePos = QPoint();
    if (m_quickAsk && m_quickAsk->isVisible()) {
        setFocus(Qt::MouseFocusReason);
    }
    m_mousePressedPos = e->pos();
    m_activeToolOffsetToMouseOnStart = QPoint();
    if (m_colorPicker->isVisible()) {
        // An open palette must not turn "right click outside" into a no-op:
        // it closes the palette and arms the same cancel the plain dark area
        // gets, still finished on release (see mouseReleaseEvent).
        if (e->button() == Qt::RightButton &&
            m_selection->getMouseSide(e->pos()) == SelectionWidget::NO_SIDE) {
            m_colorPicker->hide();
            m_rightCancelPending = true;
            return;
        }
        updateCursor();
        return;
    }
    // reset object selection if capture area selection is active
    if (m_selection->getMouseSide(e->pos()) != SelectionWidget::CENTER) {
        m_panel->setActiveLayer(-1);
    }
    if (e->button() == Qt::RightButton) {
        if (m_activeTool && m_activeTool->editMode()) {
            return;
        }
        // Right button is context sensitive: inside the selection it opens the
        // colour palette, outside it drops the shot (same path as Escape).
        // Closing the overlay here, on press, would hand the matching release
        // to the window underneath and pop that window's own context menu
        // (seen with the desktop). Arm the cancel instead and finish it in
        // mouseReleaseEvent, which still belongs to the overlay.
        if (m_selection->getMouseSide(e->pos()) == SelectionWidget::NO_SIDE) {
            m_rightCancelPending = true;
            return;
        }
        showColorPicker(m_mousePressedPos);
        return;
    } else if (e->button() == Qt::LeftButton) {
        m_mouseIsClicked = true;
        m_rightCancelPending = false;

        // Click using a tool excluding tool MOVE
        if (startDrawObjectTool(m_mousePressedPos)) {
            // return if success
            return;
        }
    }

    // Commit current tool if it has edit widget and mouse click is outside
    // of it
    if (m_toolWidget && !m_toolWidget->geometry().contains(e->pos())) {
        commitCurrentTool();
        m_panel->setToolWidget(nullptr);
        drawToolsData();
        updateLayersPanel();
    }

    selectToolItemAtPos(m_mousePressedPos);
    updateSelectionState();
    updateCursor();
}

void CaptureWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
    int activeLayerIndex = m_panel->activeLayerIndex();
    if (activeLayerIndex != -1) {
        // Start object editing
        auto activeTool = m_captureToolObjects.at(activeLayerIndex);
        if (activeTool && activeTool->type() == CaptureTool::TYPE_TEXT) {
            m_activeTool = activeTool;
            m_mouseIsClicked = false;
            m_context.mousePos = *m_activeTool->pos();
            m_captureToolObjectsBackup = m_captureToolObjects;
            m_activeTool->setEditMode(true);
            drawToolsData();
            updateLayersPanel();
            handleToolSignal(CaptureTool::REQ_ADD_CHILD_WIDGET);
            if (!m_activeTool.isNull()) {
                m_panel->setToolWidget(m_activeTool->configurationWidget());
            }
        }
    } else if (m_selection->geometry().contains(event->pos())) {
        if ((event->button() == Qt::LeftButton) &&
            (m_config.copyOnDoubleClick())) {
            CopyTool copyTool;
            connect(&copyTool,
                    &CopyTool::requestAction,
                    this,
                    &CaptureWidget::handleToolSignal);
            copyTool.pressed(m_context);
            qApp->processEvents(QEventLoop::ExcludeUserInputEvents);
        }
    }
}

void CaptureWidget::mouseMoveEvent(QMouseEvent* e)
{
    if (m_magnifier) {
        if (!m_activeButton) {
            m_magnifier->show();
            m_magnifier->update();
        } else {
            m_magnifier->hide();
        }
    }

    m_context.mousePos = e->pos();
    if (e->buttons() != Qt::LeftButton) {
        updateTool(activeButtonTool());
        updateCursor();
        return;
    }

    // The rest assumes that left mouse button is clicked
    if (!m_activeButton && m_panel->activeLayerIndex() >= 0) {
        // Move existing object
        if (!m_startMove) {
            // Check for the minimal offset to start moving an object
            if (m_startMovePos.isNull()) {
                m_startMovePos = e->pos();
            }
            if ((e->pos() - m_startMovePos).manhattanLength() >
                MOUSE_DISTANCE_TO_START_MOVING) {
                m_startMove = true;
            }
        }
        if (m_startMove) {
            QPointer<CaptureTool> activeTool =
              m_captureToolObjects.at(m_panel->activeLayerIndex());
            if (m_activeToolOffsetToMouseOnStart.isNull()) {
                setCursor(Qt::ClosedHandCursor);
                m_activeToolOffsetToMouseOnStart =
                  e->pos() - *activeTool->pos();
            }
            if (!m_activeToolIsMoved) {
                // save state before movement for undo stack
                m_captureToolObjectsBackup = m_captureToolObjects;
            }
            m_activeToolIsMoved = true;
            // update the old region of the selection, margins are added to
            // ensure selection outline is updated too
            update(paddedUpdateRect(activeTool->boundingRect()));
            activeTool->move(e->pos() - m_activeToolOffsetToMouseOnStart);
            drawToolsData();
        }
    } else if (m_activeTool) {
        // drawing with a tool
        if (m_adjustmentButtonPressed) {
            m_activeTool->drawMoveWithAdjustment(e->pos());
        } else {
            m_activeTool->drawMove(m_displayGrid ? snapToGrid(e->pos())
                                                 : e->pos());
        }
        // update drawing object
        updateTool(m_activeTool);
        // Hides the buttons under the mouse. If the mouse leaves, it shows
        // them.
        if (m_buttonHandler->buttonsAreInside()) {
            const bool containsMouse =
              m_buttonHandler->contains(m_context.mousePos);
            if (containsMouse) {
                m_buttonHandler->hide();
            } else if (m_selection->isVisible()) {
                m_buttonHandler->show();
            }
        }
    }
    updateCursor();
}

void CaptureWidget::mouseReleaseEvent(QMouseEvent* e)
{
    // Right button outside the selection: the press only armed this, the shot
    // is dropped now so the release never reaches the window below.
    if (e->button() == Qt::RightButton && m_rightCancelPending) {
        m_rightCancelPending = false;
        deleteToolWidgetOrClose();
        return;
    }
    if (e->button() == Qt::LeftButton && m_colorPicker->isVisible()) {
        // Color picker
        if (m_colorPicker->isVisible() && m_panel->activeLayerIndex() >= 0 &&
            m_context.color.isValid()) {
            pushObjectsStateToUndoStack();
        }
        m_colorPicker->setNewColor();
        m_colorPicker->hide();
        if (!m_context.color.isValid()) {
            m_context.color = ConfigHandler().drawColor();
            m_panel->show();
        }
    } else if (m_mouseIsClicked) {
        if (m_activeTool) {
            // A stroke can end under the floating toolbar without another
            // mouse move to bring it back.
            if (m_buttonHandler->buttonsAreInside() && m_selection->isVisible()) {
                m_buttonHandler->show();
            }
            m_activeTool->drawEnd(m_context.mousePos);
            if (m_activeTool->isValid()) {
                pushToolToStack();
            } else if (!m_toolWidget) {
                releaseActiveTool();
            }
        } else {
            if (m_activeToolIsMoved) {
                m_activeToolIsMoved = false;
                pushObjectsStateToUndoStack();
            }
        }
    }
    m_mouseIsClicked = false;
    m_activeToolIsMoved = false;

    updateSelectionState();
    updateCursor();
}

/**
 * Was updateThickness.
 * - Update tool mouse preview
 * - Show notifier box displaying the new thickness
 * - Update selected object thickness
 */
void CaptureWidget::setToolSize(int size)
{
    int oldSize = m_context.toolSize;
    m_context.toolSize = qBound(1, size, maxToolSize);
    updateTool(activeButtonTool());

    QScreen* topLeftScreen = QGuiAppCurrentScreen().currentScreen();
    QPoint topLeft(0, 0);
    if (topLeftScreen) {
        topLeft = topLeftScreen->geometry().topLeft();
    } else {
        QScreen* primary = QGuiApplication::primaryScreen();
        if (primary) {
            topLeft = primary->geometry().topLeft();
        }
    }
    int offset = m_notifierBox->width() / 4;
    m_notifierBox->move(mapFromGlobal(topLeft) + QPoint(offset, offset));
    m_notifierBox->showMessage(QString::number(m_context.toolSize));

    if (m_context.toolSize != oldSize) {
        emit toolSizeChanged(m_context.toolSize);
    }
}

void CaptureWidget::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape) {
        // The Escape QShortcut normally consumes this key, so reaching here
        // means it did not fire (focus landed on the capture widget itself
        // instead of a child). Escape must never be a no-op: close anyway.
        AiLog::info(QStringLiteral(
          "ESC: reached keyPressEvent, shortcut did not fire -> closing"));
        deleteToolWidgetOrClose();
        return;
    }
    // If the key is a digit, change the tool size
    bool ok;
    int digit = e->text().toInt(&ok);
    if (ok && ((e->modifiers() == Qt::NoModifier) ||
               e->modifiers() == Qt::KeypadModifier)) { // digit received
        m_toolSizeByKeyboard = 10 * m_toolSizeByKeyboard + digit;
        setToolSize(m_toolSizeByKeyboard);
        if (m_context.toolSize != m_toolSizeByKeyboard) {
            // The tool size was out of range and was clipped by setToolSize
            m_toolSizeByKeyboard = 0;
        }
    } else {
        m_toolSizeByKeyboard = 0;
    }

    if (!m_selection->isVisible()) {
        return;
    } else if (e->key() == Qt::Key_Control) {
        m_adjustmentButtonPressed = true;
        updateCursor();
    } else if (e->key() == Qt::Key_Enter) {
        // Make no difference for Return and Enter keys
        QCoreApplication::postEvent(
          this,
          new QKeyEvent(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier));
    }
}

void CaptureWidget::keyReleaseEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Control) {
        m_adjustmentButtonPressed = false;
        updateCursor();
    }
}

void CaptureWidget::wheelEvent(QWheelEvent* e)
{
    /* Mouse scroll usually gives value 120, not more or less, just how many
     * times.
     * Touchpad gives the value 2 or more (usually 2-8), it doesn't give
     * too big values like mouse wheel on normal scrolling, so it is almost
     * impossible to scroll. It's easier to calculate number of requests and do
     * not accept events faster that one in 200ms.
     * */
    int toolSizeOffset = 0;
    if (qAbs(e->angleDelta().y()) >= MOUSE_WHEEL_TRESHOLD) {
        auto const delta =
          qMax(qMin(e->angleDelta().y() / MOUSE_WHEEL_TRESHOLD, 1), -1);
        if (activeButtonTool() &&
            activeButtonTool()->handleMouseWheelEvent(
              delta, m_adjustmentButtonPressed, m_context)) {
            this->repaint();
            return;
        }
        toolSizeOffset = delta;
    } else {
        // touchpad scroll
        qint64 current = QDateTime::currentMSecsSinceEpoch();
        if ((current - m_lastMouseWheel) > 200) {
            if (e->angleDelta().y() > 0) {
                toolSizeOffset = 1;
            } else if (e->angleDelta().y() < 0) {
                toolSizeOffset = -1;
            }
            m_lastMouseWheel = current;
        } else {
            return;
        }
    }

    setToolSize(m_context.toolSize + toolSizeOffset);
}

void CaptureWidget::resizeEvent(QResizeEvent* e)
{
    QWidget::resizeEvent(e);
    m_context.widgetOffset = mapToGlobal(QPoint(0, 0));
    if (!m_context.fullscreen) {
        m_panel->setFixedHeight(height());
        m_buttonHandler->updateScreenRegions(rect());
    }
    if (m_ocrPanel != nullptr && m_ocrPanel->isVisible() && m_selection != nullptr) {
        m_ocrPanel->relocate(m_selection->geometry().normalized());
    }
}

void CaptureWidget::moveEvent(QMoveEvent* e)
{
    QWidget::moveEvent(e);
    m_context.widgetOffset = mapToGlobal(QPoint(0, 0));
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    // If a compositor moved the window to the wrong screen, move it back
    if (m_context.fullscreen && m_selectedScreen &&
        geometry().topLeft() != m_selectedScreen->geometry().topLeft()) {
        move(m_selectedScreen->geometry().topLeft());
    }
#endif
}

void CaptureWidget::changeEvent(QEvent* e)
{
    if (e->type() == QEvent::ActivationChange) {
        QPoint bottomRight = rect().bottomRight();
        // Update the message in the bottom right corner. A rough estimate is
        // used for the update rect
        update(QRect(bottomRight - QPoint(1000, 200), bottomRight));
    }
}

void CaptureWidget::initContext(bool fullscreen, const CaptureRequest& req)
{
    m_context.color = m_config.drawColor();
    m_context.widgetOffset = mapToGlobal(QPoint(0, 0));
    m_context.mousePos = mapFromGlobal(QCursor::pos());
    m_context.toolSize = m_config.drawThickness();
    m_context.fullscreen = fullscreen;

    // initialize m_context.request
    m_context.request = req;
}

void CaptureWidget::initPanel()
{
    // Use widget-local coordinates (rect()) for all child widgets
    // Child widgets use parent-relative coordinate system, not global screen
    // coords
    QRect panelRect = rect();

    if (ConfigHandler().showSidePanelButton()) {
        auto* panelToggleButton =
          new OrientablePushButton(tr("Tool Settings"), this);
        makeChild(panelToggleButton);
        panelToggleButton->setColor(m_uiColor);
        panelToggleButton->setOrientation(
          OrientablePushButton::VerticalBottomToTop);
#if defined(Q_OS_MACOS)
        panelToggleButton->move(
          0,
          static_cast<int>(panelRect.height() / 2) -
            static_cast<int>(panelToggleButton->width() / 2));
#else
        // panelRect is already adjusted for DPR, so centering calculations work
        // correctly
        panelToggleButton->move(panelRect.x(),
                                panelRect.y() + panelRect.height() / 2 -
                                  panelToggleButton->width() / 2);
#endif
        panelToggleButton->setCursor(Qt::ArrowCursor);
        (new DraggableWidgetMaker(this))->makeDraggable(panelToggleButton);
        connect(panelToggleButton,
                &QPushButton::clicked,
                this,
                &CaptureWidget::togglePanel);
    }

    m_panel = new UtilityPanel(this);
    m_panel->hide();
    makeChild(m_panel);
#if defined(Q_OS_MACOS)
    m_panel->setFixedWidth(static_cast<int>(m_colorPicker->width() * 1.5));
    m_panel->setFixedHeight(height());
#else
    // Panel uses widget-local coordinates (parent-relative)
    panelRect.setWidth(m_colorPicker->width() * 1.5);
    m_panel->setGeometry(panelRect);
#endif
    connect(m_panel,
            &UtilityPanel::layerChanged,
            this,
            &CaptureWidget::updateActiveLayer);
    connect(m_panel,
            &UtilityPanel::moveUpClicked,
            this,
            &CaptureWidget::onMoveCaptureToolUp);
    connect(m_panel,
            &UtilityPanel::moveDownClicked,
            this,
            &CaptureWidget::onMoveCaptureToolDown);

    m_sidePanel = new SidePanelWidget(&m_context.screenshot, this);
    connect(m_sidePanel,
            &SidePanelWidget::colorChanged,
            this,
            &CaptureWidget::setDrawColor);
    connect(m_sidePanel,
            &SidePanelWidget::toolSizeChanged,
            this,
            &CaptureWidget::onToolSizeChanged);
    connect(this,
            &CaptureWidget::colorChanged,
            m_sidePanel,
            &SidePanelWidget::onColorChanged);
    connect(this,
            &CaptureWidget::toolSizeChanged,
            m_sidePanel,
            &SidePanelWidget::onToolSizeChanged);
    connect(m_sidePanel,
            &SidePanelWidget::togglePanel,
            m_panel,
            &UtilityPanel::toggle);
    connect(
      m_sidePanel, &SidePanelWidget::showPanel, m_panel, &UtilityPanel::show);
    connect(
      m_sidePanel, &SidePanelWidget::hidePanel, m_panel, &UtilityPanel::hide);
    connect(m_sidePanel,
            &SidePanelWidget::displayGridChanged,
            this,
            &CaptureWidget::onDisplayGridChanged);
    connect(m_sidePanel,
            &SidePanelWidget::gridSizeChanged,
            this,
            &CaptureWidget::onGridSizeChanged);
    // TODO replace with a CaptureWidget signal
    emit m_sidePanel->colorChanged(m_context.color);
    emit toolSizeChanged(m_context.toolSize);
    m_panel->pushWidget(m_sidePanel);

    // Fill undo/redo/history list widget
    m_panel->fillCaptureTools(m_captureToolObjects.captureToolObjects());
}

#if !defined(DISABLE_UPDATE_CHECKER)
void CaptureWidget::showAppUpdateNotification(const QString& appLatestVersion,
                                              const QString& appLatestUrl)
{
    if (!ConfigHandler().checkForUpdates()) {
        // option check for updates disabled
        return;
    }
    if (nullptr == m_updateNotificationWidget) {
        m_updateNotificationWidget =
          new UpdateNotificationWidget(this, appLatestVersion, appLatestUrl);
    }
#if defined(Q_OS_MACOS)
    int ax = (width() - m_updateNotificationWidget->width()) / 2;
#else
    QRect helpRect;
    QScreen* currentScreen = QGuiAppCurrentScreen().currentScreen();
    if (currentScreen) {
        helpRect = currentScreen->geometry();
    } else {
        helpRect = QGuiApplication::primaryScreen()->geometry();
    }
    int ax = helpRect.left() +
             ((helpRect.width() - m_updateNotificationWidget->width()) / 2);
#endif
    m_updateNotificationWidget->move(ax, 0);
    makeChild(m_updateNotificationWidget);
    m_updateNotificationWidget->show();
}
#endif

void CaptureWidget::initSelection()
{
    // Be mindful of the order of statements, so that slots are called properly
    m_selection = new SelectionWidget(m_uiColor, this);
    QRect initialSelection = m_context.request.initialSelection();
    connect(m_selection, &SelectionWidget::geometryChanged, this, [this]() {
        QRect constrainedToCaptureArea =
          m_selection->geometry().intersected(rect());
        m_context.selection = extendedRect(constrainedToCaptureArea);

        m_buttonHandler->hide();
        if (m_quickAsk) {
            m_quickAsk->hide();
        }
        updateCursor();
        updateSizeIndicator();
        OverlayMessage::pop();
        // A moved or resized selection makes the old translation stale: drop
        // it (and any pending answer) and let the next click start over.
        if (m_autoTranslateTimer != nullptr) {
            m_autoTranslateTimer->stop();
        }
        if (m_translate != nullptr &&
            (m_translate->state() != translate::InlineTranslator::State::Idle ||
             !m_translateSelection.isEmpty())) {
            resetInlineTranslation();
        }
        // The OCR side panel describes the old selection: drop it as well.
        if (m_ocrPanel != nullptr &&
            (m_ocrPanel->isVisible() || m_ocrPanelRequest != 0)) {
            resetOcrPanel();
        }
    });
    connect(m_selection, &SelectionWidget::geometrySettled, this, [this]() {
        if (m_selection->isVisibleTo(this)) {
            // The launcher timer already ran out while the user was still
            // drawing: take the shot now that there is something to take.
            if (m_autoAcceptPending) {
                acceptAutomatically();
                return;
            }
            if (!m_aiSelectionCommitted && !m_context.selection.isEmpty()) {
                m_aiSelectionCommitted = true;
                // A legacy listener may request the clean selection. Normal
                // captures have no listener and need no speculative crop.
                if (isSignalConnected(QMetaMethod::fromSignal(
                      &CaptureWidget::selectionCommitted))) {
                    const auto& original = m_context.origScreenshot;
                    emit selectionCommitted(
                      original.rect() == m_context.selection
                        ? original.toImage()
                        : original.copy(m_context.selection).toImage());
                }
            }
            auto& req = m_context.request;
            if (req.tasks() & CaptureRequest::ACCEPT_ON_SELECT) {
                req.removeTask(CaptureRequest::ACCEPT_ON_SELECT);
                m_captureDone = true;
                close();
            }
            m_buttonHandler->updatePosition(m_selection->geometry());
            m_buttonHandler->show();
            if (m_quickAsk) {
                m_quickAsk->place(m_selection->geometry());
            }
            if (m_autoTranslateTimer != nullptr && m_translate != nullptr &&
                ConfigHandler().translateAutoAfterCapture() &&
                !m_context.selection.isEmpty()) {
                m_autoTranslateTimer->start(); // debounced: ignores quick drags
            }
        } else {
            m_buttonHandler->hide();
            if (m_quickAsk) {
                m_quickAsk->hide();
            }
        }
    });
    connect(m_selection, &SelectionWidget::visibilityChanged, this, [this]() {
        if (m_quickAsk && !m_selection->isVisible()) {
            m_quickAsk->hide();
        }
        if (!m_selection->isVisible() && !m_helpMessage.isEmpty()) {
            OverlayMessage::push(m_helpMessage);
        }
    });
    if (!initialSelection.isNull()) {
        const qreal scale = m_context.screenshot.devicePixelRatio();
        initialSelection.setTop(initialSelection.top() / scale);
        initialSelection.setBottom(initialSelection.bottom() / scale);
        initialSelection.setLeft(initialSelection.left() / scale);
        initialSelection.setRight(initialSelection.right() / scale);
    }
    m_selection->setGeometry(initialSelection);
    m_selection->setVisible(!initialSelection.isNull());
    if (!initialSelection.isNull()) {
        m_context.selection = extendedRect(m_selection->geometry());
        updateSizeIndicator();
        emit m_selection->geometrySettled();
    }
    // Launcher "delayed capture": the countdown runs from the moment the
    // overlay appears, so region mode lets the user draw first and finishes by
    // itself when the time is up.
    if (m_context.request.autoAcceptAfter() > 0) {
        startAutoAcceptTimer(m_context.request.autoAcceptAfter());
    }
}

void CaptureWidget::startAutoAcceptTimer(int ms)
{
    if (ms <= 0) {
        return;
    }
    if (m_autoAcceptTimer == nullptr) {
        m_autoAcceptTimer = new QTimer(this);
        m_autoAcceptTimer->setSingleShot(true);
        connect(m_autoAcceptTimer,
                &QTimer::timeout,
                this,
                &CaptureWidget::autoAcceptNow);
    }
    m_autoAcceptTimer->start(ms);
}

void CaptureWidget::autoAcceptNow()
{
    if (m_captureDone) {
        return;
    }
    const bool hasSelection =
      !m_context.selection.isEmpty() && m_selection &&
      m_selection->isVisibleTo(this);
    if (!hasSelection || m_mouseIsClicked) {
        // Nothing selected yet, or the user is still dragging: do not steal
        // the capture mid-gesture. The next settled selection is exported.
        m_autoAcceptPending = true;
        return;
    }
    acceptAutomatically();
}

void CaptureWidget::acceptAutomatically()
{
    if (m_captureDone || m_context.selection.isEmpty()) {
        return;
    }
    m_autoAcceptPending = false;
    if (m_autoAcceptTimer) {
        m_autoAcceptTimer->stop();
    }
    // Same contract as the ✓ button: with no export task the shot goes to the
    // clipboard instead of silently doing nothing.
    if (m_context.request.tasks() == CaptureRequest::NO_TASK) {
        m_context.request.addTask(CaptureRequest::COPY);
    }
    m_captureDone = true;
    close();
}

void CaptureWidget::setState(CaptureToolButton* b)
{
    if (!b) {
        return;
    }

    commitCurrentTool();
    if (m_toolWidget && m_activeTool) {
        if (m_activeTool->isValid()) {
            pushToolToStack();
        } else {
            releaseActiveTool();
        }
    }
    if (m_activeButton != b) {
        auto backup = m_activeTool;
        // The tool is active during the pressed().
        // This must be done in order to handle tool requests correctly.
        m_activeTool = b->tool();
        m_activeTool->pressed(m_context);
        m_activeTool = backup;
    }

    if (b->tool()->isSelectable()) {
        if (m_activeButton != b) {
            if (m_activeButton) {
                m_activeButton->setToolActive(false);
            }
            m_activeButton = b;
            m_activeButton->setToolActive(true);
            m_panel->setActiveLayer(-1);
            m_panel->setToolWidget(b->tool()->configurationWidget());
        } else if (m_activeButton) {
            m_panel->clearToolWidget();
            m_activeButton->setToolActive(false);
            m_activeButton = nullptr;
        }
        m_context.toolSize = ConfigHandler().toolSize(activeButtonToolType());
        emit toolSizeChanged(m_context.toolSize);
        updateCursor();
        updateSelectionState();
        updateTool(b->tool());
    }
}

void CaptureWidget::handleToolSignal(CaptureTool::Request r)
{
    switch (r) {
        case CaptureTool::REQ_CLOSE_GUI:
            // Accepting is "copy and get out of the way". Hanging a shot on
            // the rope is the pin gesture, handled in FlameshotDaemon::attachPin.
            close();
            break;
        case CaptureTool::REQ_HIDE_GUI:
            hide();
            break;
        case CaptureTool::REQ_UNDO_MODIFICATION:
            undo();
            break;
        case CaptureTool::REQ_REDO_MODIFICATION:
            redo();
            break;
        case CaptureTool::REQ_SHOW_COLOR_PICKER:
            // TODO
            break;
        case CaptureTool::REQ_CAPTURE_DONE_OK:
            m_captureDone = true;
            break;
        case CaptureTool::REQ_CLEAR_SELECTION:
            if (m_panel->activeLayerIndex() >= 0) {
                m_panel->setActiveLayer(-1);
                drawToolsData(false);
            }
            break;
        case CaptureTool::REQ_HANG_ON_ROPE: {
            ConfigHandler config;
            if (!config.value(QStringLiteral("ropeEnabled")).toBool()) {
                // Keep the overlay open: nothing was taken, the user just has
                // to switch the feature on first.
                OverlayMessage::push(
                  tr("图绳未开启，请在 设置 → 常规 中打开图绳"));
                break;
            }
            hangSelectionOnRope();
            break;
        }
        case CaptureTool::REQ_SCROLL_CAPTURE:
            startScrollCapture();
            break;
        case CaptureTool::REQ_TEXT_OCR:
            startOcrTextRecognition();
            break;
        case CaptureTool::REQ_TRANSLATE: {
            // In-place translation: stay on this overlay and draw the
            // translated text over the selection itself. A further click
            // toggles between the translation and the untouched screenshot.
            if (m_selection == nullptr || m_selection->geometry().isEmpty()) {
                OverlayMessage::push(tr("请先框选一块带文字的区域"));
                break;
            }
            if (m_translate == nullptr) {
                break;
            }
            // Starting/toggling the translation takes the visual stage: the
            // OCR text panel would overlap the translated picture.
            resetOcrPanel();
            if (m_autoTranslateTimer != nullptr) {
                m_autoTranslateTimer->stop();
            }
            QString direction = ConfigHandler().translateTargetDirection();
            if (direction.isEmpty()) {
                direction = QStringLiteral("auto");
            }
            if (m_translate->isBusy()) {
                break;
            }
            const bool sameSelection = !m_translateSelection.isEmpty() &&
                                       m_translateSelection == m_context.selection;
            const QString requested = direction == QStringLiteral("auto")
                                        ? QStringLiteral("auto")
                                        : direction;
            if (sameSelection && m_translate->hasResult() &&
                m_translate->requestedDirection() == requested) {
                const bool show = !m_translate->showTranslation();
                m_translate->setShowTranslation(show);
                update();
                break;
            }
            if (sameSelection && m_translate->hasOcr()) {
                // Direction changed since the OCR pass: only translate again.
                if (m_selection != nullptr) {
                    m_translateTarget = QRectF(m_selection->geometry().normalized());
                }
                m_translate->retranslate(requested);
                update();
                break;
            }
            startInlineTranslation(requested);
            break;
        }
        case CaptureTool::REQ_AI_SEARCH:
            // Stay on screen: the overlay has to remain behind the
            // (always-on-top) AI window so the user can keep looking at what
            // was selected. Do NOT close() here - a leftover overlay no longer
            // swallows the shortcut, because Flameshot::gui() replaces it with
            // a fresh capture on the next Alt+A (INVARIANTS §2.5).
            askAi({});
            break;
        case CaptureTool::REQ_ADD_CHILD_WIDGET:
            if (!m_activeTool) {
                break;
            }
            if (m_toolWidget) {
                m_toolWidget->hide();
                delete m_toolWidget;
                m_toolWidget = nullptr;
            }
            m_toolWidget = m_activeTool->widget();
            if (m_toolWidget) {
                makeChild(m_toolWidget);
                m_toolWidget->move(m_context.mousePos);
                m_toolWidget->show();
                m_toolWidget->setFocus();
            }
            break;
        case CaptureTool::REQ_ADD_EXTERNAL_WIDGETS:
            if (!m_activeTool) {
                break;
            } else {
                QWidget* w = m_activeTool->widget();
                w->setAttribute(Qt::WA_DeleteOnClose);
                w->activateWindow();
                w->show();
                Flameshot::instance()->setExternalWidget(true);
            }
            break;
        case CaptureTool::REQ_INCREASE_TOOL_SIZE:
            setToolSize(m_context.toolSize + 1);
            break;
        case CaptureTool::REQ_DECREASE_TOOL_SIZE:
            setToolSize(m_context.toolSize - 1);
            break;
        case CaptureTool::REQ_COMMIT_CURRENT_TOOL: {
            const bool editingExistingTool =
              m_activeTool && m_activeTool->editMode();
            if (commitCurrentTool()) {
                if (editingExistingTool) {
                    m_panel->setToolWidget(nullptr);
                }
                drawToolsData();
                updateLayersPanel();
            }
            break;
        }
        default:
            break;
    }
}

/**
 * Was setDrawThickness
 * - Update config options
 * - Update tool object thickness
 */
void CaptureWidget::onToolSizeChanged(int t)
{

    m_context.toolSize = t;

    // Persist the new size straight away. This was previously deferred until
    // the NotifierBox finished hiding, which meant a size set from the side
    // panel was never saved at all, since that path never shows the notifier,
    // and a size set with the wheel or the keyboard was lost whenever the
    // capture was completed before the notifier's timeout had elapsed.
    m_config.setToolSize(activeButtonToolType(), t);

    CaptureTool* tool = activeButtonTool();
    if (tool && tool->showMousePreview()) {
        setCursor(Qt::BlankCursor);
        tool->onSizeChanged(t);
    }

    // update tool size of object being drawn
    if (m_activeTool != nullptr) {
        updateTool(m_activeTool);
    }

    // update tool size of selected object
    auto toolItem = activeToolObject();
    if (toolItem) {
        // Change thickness
        toolItem->onSizeChanged(t);
        if (!m_existingObjectIsChanged) {
            m_captureToolObjectsBackup = m_captureToolObjects;
            m_existingObjectIsChanged = true;
        }
        drawToolsData();
        updateTool(toolItem);
    }

    // Force a repaint to prevent artifacting
    this->repaint();
}

void CaptureWidget::setDrawColor(const QColor& c)
{
    m_context.color = c;
    if (m_context.color.isValid()) {
        ConfigHandler().setDrawColor(m_context.color);
        emit colorChanged(c);
        // Update mouse preview
        updateTool(activeButtonTool());

        // change color for the active tool
        auto toolItem = activeToolObject();
        if (toolItem) {
            // Change color
            toolItem->onColorChanged(c);
            drawToolsData();
        }
    }
}

void CaptureWidget::updateActiveLayer(int layer)
{
    // TODO - refactor this part, make all objects to work with
    // m_activeTool->isChanged() and remove m_existingObjectIsChanged
    if (m_activeTool && m_activeTool->type() == CaptureTool::TYPE_TEXT &&
        m_activeTool->isChanged()) {
        commitCurrentTool();
    }

    if (m_toolWidget) {
        // Release active tool if it is in the editing mode but not changed and
        // has editing widget (ex: text tool)
        releaseActiveTool();
    }

    if (m_existingObjectIsChanged) {
        m_existingObjectIsChanged = false;
        pushObjectsStateToUndoStack();
    }
    drawToolsData();
    drawObjectSelection();
    updateSelectionState();
}

void CaptureWidget::onMoveCaptureToolUp(int captureToolIndex)
{
    m_captureToolObjectsBackup = m_captureToolObjects;
    pushObjectsStateToUndoStack();
    auto tool = m_captureToolObjects.at(captureToolIndex);
    m_captureToolObjects.removeAt(captureToolIndex);
    m_captureToolObjects.insert(captureToolIndex - 1, tool);
    updateLayersPanel();
}

void CaptureWidget::onMoveCaptureToolDown(int captureToolIndex)
{
    m_captureToolObjectsBackup = m_captureToolObjects;
    pushObjectsStateToUndoStack();
    auto tool = m_captureToolObjects.at(captureToolIndex);
    m_captureToolObjects.removeAt(captureToolIndex);
    m_captureToolObjects.insert(captureToolIndex + 1, tool);
    updateLayersPanel();
}

void CaptureWidget::selectAll()
{
    m_selection->show();
    m_selection->setGeometry(rect());
    emit m_selection->geometrySettled();
    m_buttonHandler->show();
    updateSelectionState();
}

void CaptureWidget::removeToolObject(int index)
{
    --index;
    if (index >= 0 && index < m_captureToolObjects.size()) {
        // in case this tool is circle counter
        const CaptureTool::Type currentToolType =
          m_captureToolObjects.at(index)->type();
        m_captureToolObjectsBackup = m_captureToolObjects;
        update(
          paddedUpdateRect(m_captureToolObjects.at(index)->boundingRect()));
        if (currentToolType == CaptureTool::TYPE_CIRCLECOUNT) {
            int removedCircleCount = m_captureToolObjects.at(index)->count();
            --m_context.circleCount;
            // Decrement circle counter numbers starting from deleted circle
            for (int cnt = 0; cnt < m_captureToolObjects.size(); cnt++) {
                auto toolItem = m_captureToolObjects.at(cnt);
                if (toolItem->type() != CaptureTool::TYPE_CIRCLECOUNT) {
                    continue;
                }
                auto circleTool = m_captureToolObjects.at(cnt);
                if (circleTool->count() >= removedCircleCount) {
                    circleTool->setCount(circleTool->count() - 1);
                }
            }
        }
        m_captureToolObjects.removeAt(index);
        pushObjectsStateToUndoStack();
        drawToolsData();
        updateLayersPanel();
    }
}

void CaptureWidget::initShortcuts()
{
    newShortcut(
      QKeySequence(ConfigHandler().shortcut("TYPE_UNDO")), this, SLOT(undo()));

    newShortcut(
      QKeySequence(ConfigHandler().shortcut("TYPE_REDO")), this, SLOT(redo()));

    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_TOGGLE_PANEL")),
                this,
                SLOT(togglePanel()));
    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_GRAB_COLOR")),
                this,
                SLOT(startColorGrab()));

    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_RESIZE_LEFT")),
                m_selection,
                SLOT(resizeLeft()));
    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_RESIZE_RIGHT")),
                m_selection,
                SLOT(resizeRight()));
    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_RESIZE_UP")),
                m_selection,
                SLOT(resizeUp()));
    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_RESIZE_DOWN")),
                m_selection,
                SLOT(resizeDown()));
    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_SYM_RESIZE_LEFT")),
                m_selection,
                SLOT(symResizeLeft()));
    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_SYM_RESIZE_RIGHT")),
                m_selection,
                SLOT(symResizeRight()));
    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_SYM_RESIZE_UP")),
                m_selection,
                SLOT(symResizeUp()));
    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_SYM_RESIZE_DOWN")),
                m_selection,
                SLOT(symResizeDown()));

    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_MOVE_LEFT")),
                m_selection,
                SLOT(moveLeft()));
    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_MOVE_RIGHT")),
                m_selection,
                SLOT(moveRight()));
    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_MOVE_UP")),
                m_selection,
                SLOT(moveUp()));
    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_MOVE_DOWN")),
                m_selection,
                SLOT(moveDown()));

    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_CANCEL")),
                this,
                SLOT(cancel()));

    newShortcut(
      QKeySequence(ConfigHandler().shortcut("TYPE_DELETE_CURRENT_TOOL")),
      this,
      SLOT(deleteCurrentTool()));

    newShortcut(
      QKeySequence(ConfigHandler().shortcut("TYPE_COMMIT_CURRENT_TOOL")),
      this,
      SLOT(commitCurrentTool()));

    newShortcut(QKeySequence(ConfigHandler().shortcut("TYPE_SELECT_ALL")),
                this,
                SLOT(selectAll()));

    newShortcut(Qt::Key_Escape, this, SLOT(deleteToolWidgetOrClose()));
}

void CaptureWidget::deleteCurrentTool()
{
    int oldToolSize = m_context.toolSize;
    m_panel->slotButtonDelete(true);
    drawObjectSelection();
    if (oldToolSize != m_context.toolSize) {
        emit toolSizeChanged(m_context.toolSize);
    }
}

void CaptureWidget::updateSizeIndicator()
{
    if (m_config.showSelectionGeometry()) {
        showxywh();
    }
    if (m_sizeIndButton) {
        const QRect& selection = extendedSelection();
        m_sizeIndButton->setText(
          QStringLiteral("%1\n%2").arg(selection.width(), selection.height()));
    }
}

void CaptureWidget::updateCursor()
{
    if (m_colorPicker && m_colorPicker->isVisible()) {
        setCursor(Qt::ArrowCursor);
    } else if (m_activeButton != nullptr &&
               activeButtonToolType() != CaptureTool::TYPE_MOVESELECTION) {
        setCursor(Qt::CrossCursor);
    } else if (m_selection->getMouseSide(mapFromGlobal(QCursor::pos())) !=
               SelectionWidget::NO_SIDE) {
        setCursor(m_selection->cursor());
    } else if (activeButtonToolType() == CaptureTool::TYPE_MOVESELECTION) {
        setCursor(Qt::OpenHandCursor);
    } else {
        setCursor(Qt::CrossCursor);
    }
}

void CaptureWidget::updateSelectionState()
{
    auto toolType = activeButtonToolType();
    if (toolType == CaptureTool::TYPE_MOVESELECTION) {
        m_selection->setIdleCentralCursor(Qt::OpenHandCursor);
        m_selection->setIgnoreMouse(false);
    } else {
        m_selection->setIdleCentralCursor(Qt::ArrowCursor);
        if (toolType == CaptureTool::NONE) {
            m_selection->setIgnoreMouse(m_panel->activeLayerIndex() != -1);
        } else {
            m_selection->setIgnoreMouse(true);
        }
    }
}

void CaptureWidget::updateTool(CaptureTool* tool)
{
    if (!tool || !tool->showMousePreview()) {
        return;
    }

    static QRect oldPreviewRect, oldToolObjectRect;

    QRect previewRect(tool->mousePreviewRect(m_context));
    previewRect += QMargins(previewRect.width(),
                            previewRect.height(),
                            previewRect.width(),
                            previewRect.height());

    QRect toolObjectRect = paddedUpdateRect(tool->boundingRect());

    // old rects are united with current rects to handle sudden mouse movement
    update(previewRect);
    update(toolObjectRect);
    update(oldPreviewRect);
    update(oldToolObjectRect);

    oldPreviewRect = previewRect;
    oldToolObjectRect = toolObjectRect;
}

void CaptureWidget::updateLayersPanel()
{
    m_panel->fillCaptureTools(m_captureToolObjects.captureToolObjects());
}

void CaptureWidget::pushToolToStack()
{
    // append current tool to the new state
    if (m_activeTool && m_activeButton) {
        disconnect(this,
                   &CaptureWidget::colorChanged,
                   m_activeTool,
                   &CaptureTool::onColorChanged);
        disconnect(this,
                   &CaptureWidget::toolSizeChanged,
                   m_activeTool,
                   &CaptureTool::onSizeChanged);
        if (m_panel->toolWidget()) {
            disconnect(m_panel->toolWidget(), nullptr, m_activeTool, nullptr);
        }

        // disable signal connect for updating layer because it may call this
        // function again on text objects
        m_panel->blockSignals(true);

        m_captureToolObjectsBackup = m_captureToolObjects;
        m_captureToolObjects.append(m_activeTool);
        pushObjectsStateToUndoStack();
        releaseActiveTool();
        drawToolsData();
        updateLayersPanel();

        // restore signal connection for updating layer
        m_panel->blockSignals(false);
    }
}

void CaptureWidget::drawToolsData(bool drawSelection)
{
    // TODO refactor this for performance. The objects should not all be updated
    // at once every time
    QPixmap pixmapItem = m_context.origScreenshot;
    for (const auto& toolItem : m_captureToolObjects.captureToolObjects()) {
        processPixmapWithTool(&pixmapItem, toolItem);
        update(paddedUpdateRect(toolItem->boundingRect()));
    }

    m_context.screenshot = pixmapItem;
    if (drawSelection) {
        drawObjectSelection();
    }
}

void CaptureWidget::drawObjectSelection()
{
    auto toolItem = activeToolObject();
    if (toolItem && !toolItem->editMode()) {
        QPainter painter(&m_context.screenshot);
        toolItem->drawObjectSelection(painter);
        // TODO move this elsewhere
        if (m_context.toolSize != toolItem->size()) {
            m_context.toolSize = toolItem->size();
        }
        if (activeToolObject() && m_activeButton) {
            uncheckActiveTool();
        }
    }
}

void CaptureWidget::processPixmapWithTool(QPixmap* pixmap, CaptureTool* tool)
{
    QPainter painter(pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    tool->process(painter, *pixmap);
}

CaptureTool* CaptureWidget::activeButtonTool() const
{
    if (m_activeButton == nullptr) {
        return nullptr;
    }
    return m_activeButton->tool();
}

CaptureTool::Type CaptureWidget::activeButtonToolType() const
{
    auto* activeTool = activeButtonTool();
    if (activeTool == nullptr) {
        return CaptureTool::NONE;
    }
    return activeTool->type();
}

QPoint CaptureWidget::snapToGrid(const QPoint& point) const
{
    QPoint snapPoint = mapToGlobal(point);

    const auto scale{ m_context.screenshot.devicePixelRatio() };

    snapPoint.setX((qRound(snapPoint.x() / double(m_gridSize)) * m_gridSize));
    snapPoint.setY((qRound(snapPoint.y() / double(m_gridSize)) * m_gridSize));

    return mapFromGlobal(snapPoint);
}

QPointer<CaptureTool> CaptureWidget::activeToolObject()
{
    return m_captureToolObjects.at(m_panel->activeLayerIndex());
}

void CaptureWidget::makeChild(QWidget* w)
{
    w->setParent(this);
    w->installEventFilter(m_eventFilter);
}

void CaptureWidget::restoreCircleCountState()
{
    int largest = 0;
    for (int cnt = 0; cnt < m_captureToolObjects.size(); cnt++) {
        auto toolItem = m_captureToolObjects.at(cnt);
        if (toolItem->type() != CaptureTool::TYPE_CIRCLECOUNT) {
            continue;
        }
        if (toolItem->count() > largest) {
            largest = toolItem->count();
        }
    }
    m_context.circleCount = largest + 1;
}

/**
 * @brief Wrapper around `new QShortcut`, properly handling Enter/Return.
 */
QList<QShortcut*> CaptureWidget::newShortcut(const QKeySequence& key,
                                             QWidget* parent,
                                             const char* slot)
{
    QList<QShortcut*> shortcuts;
    QString strKey = key.toString();
    if (strKey.contains("Enter") || strKey.contains("Return")) {
        strKey.replace("Enter", "Return");
        shortcuts << new QShortcut(strKey, parent, slot);
        strKey.replace("Return", "Enter");
        shortcuts << new QShortcut(strKey, parent, slot);
    } else {
        shortcuts << new QShortcut(key, parent, slot);
    }
    return shortcuts;
}

void CaptureWidget::togglePanel()
{
    m_panel->toggle();
}

void CaptureWidget::childEnter()
{
    m_previewEnabled = false;
    updateTool(activeButtonTool());
}

void CaptureWidget::childLeave()
{
    m_previewEnabled = true;
    updateTool(activeButtonTool());
}

void CaptureWidget::setCaptureToolObjects(
  const CaptureToolObjects& captureToolObjects)
{
    // Used for undo/redo
    m_captureToolObjects = captureToolObjects;
    drawToolsData();
    updateLayersPanel();
    drawObjectSelection();
}

void CaptureWidget::undo()
{
    if (m_activeTool &&
        (m_activeTool->isChanged() || m_activeTool->editMode())) {
        // Remove selection on undo, at the same time commit current tool will
        // be called
        m_panel->setActiveLayer(-1);
    }

    // drawToolsData is called twice to update both previous and new regions
    // FIXME this is a temporary workaround
    drawToolsData();
    m_undoStack.undo();
    drawToolsData();
    updateLayersPanel();

    restoreCircleCountState();
}

void CaptureWidget::redo()
{
    // drawToolsData is called twice to update both previous and new regions
    // FIXME this is a temporary workaround
    drawToolsData();
    m_undoStack.redo();
    drawToolsData();
    update();
    updateLayersPanel();

    restoreCircleCountState();
}

void CaptureWidget::cancel()
{
    if (m_activeButton != nullptr) {
        uncheckActiveTool();
    }
    if (m_panel) {
        m_panel->setActiveLayer(-1);
    }
    if (m_toolWidget) {
        m_toolWidget->hide();
        delete m_toolWidget;
        m_toolWidget = nullptr;
    }
    m_selection->hide();
    emit m_selection->geometrySettled();
}

QRect CaptureWidget::extendedSelection() const
{
    if (m_selection == nullptr) {
        return {};
    }
    QRect r = m_selection->geometry();
    return extendedRect(r);
}

QRect CaptureWidget::extendedRect(const QRect& r) const
{
    auto devicePixelRatio = m_context.screenshot.devicePixelRatio();
    return { static_cast<int>(r.left() * devicePixelRatio),
             static_cast<int>(r.top() * devicePixelRatio),
             static_cast<int>(r.width() * devicePixelRatio),
             static_cast<int>(r.height() * devicePixelRatio) };
}

QRect CaptureWidget::paddedUpdateRect(const QRect& r) const
{
    if (r.isNull()) {
        return r;
    } else {
        return r + QMargins(20, 20, 20, 20);
    }
}

void CaptureWidget::drawErrorMessage(const QString& msg, QPainter* painter)
{
    auto textRect = painter->fontMetrics().boundingRect(msg);
    int w = textRect.width(), h = textRect.height();
    textRect = {
        size().width() - w - 10, size().height() - h - 5, w + 100, h + 100
    };
    QScreen* currentScreen = QGuiAppCurrentScreen().currentScreen();

    if (!textRect.contains(QCursor::pos(currentScreen))) {
        QColor textColor(Qt::white);
        painter->setPen(textColor);
        painter->drawText(textRect, msg);
    }
}

void CaptureWidget::drawInactiveRegion(QPainter* painter)
{
    QColor overlayColor(0, 0, 0, m_opacity);
    painter->setBrush(overlayColor);
    QRect r;
    if (m_selection->isVisible()) {
        r = m_selection->geometry().normalized();
    }
    QRegion grey(rect());
    grey = grey.subtracted(r);

    painter->setClipRegion(grey);
    painter->drawRect(-1, -1, rect().width() + 1, rect().height() + 1);
}
