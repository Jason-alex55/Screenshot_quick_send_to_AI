// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ropewindow.h"
#include "utils/uitheme.h"

#include "ai/ailogging.h"
#include "ropeflight.h"
#include "ropenoteeditor.h"
#include "ropestore.h"
#include "utils/confighandler.h"

#include <QApplication>
#include <QCursor>
#include <QDateTime>
#include <QDrag>
#include <QElapsedTimer>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QImage>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QUrl>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <utility>

#if defined(Q_OS_WIN)
// windows.h defines min/max as macros, which breaks every std::min below.
#define NOMINMAX
#include <windows.h>
#endif

namespace {
// Geometry, all in device-independent pixels.
constexpr int kStripHeight = 220;  // window height while revealed
constexpr int kRopeTop = 18;       // y of the line at both ends
constexpr qreal kSagBase = 18.0;   // sag with an empty rope
constexpr qreal kSagPerCard = 1.2; // extra sag per card, capped at 7 cards
constexpr qreal kSagCardCap = 7.0;
constexpr int kCardGap = 172;      // spacing between card centres
constexpr int kNoteSlot = 64;      // add button at the end of the row
constexpr int kCardPadding = 8;    // white print border
constexpr int kEdgeInset = 24;     // free space at both ends of the line
constexpr int kCardTopOffset = 12; // card top below the line
constexpr int kClipWidth = 16;
constexpr int kClipHeight = 30;
// The right-click "delete" pill under a card.
constexpr int kDeleteButtonW = 62;
constexpr int kDeleteButtonH = 26;
constexpr int kDeleteButtonGap = 10; // below the print

// Timing, copied from the reference implementation.
constexpr int kEdgeDwellMs = 320;   // hover this long to slide down
constexpr int kAwayHideMs = 1200;   // idle this long to slide back up
constexpr int kFrameMs = 16;
constexpr int kEdgePollMs = 30;
constexpr int kDoubleClickGraceMs = 240;

// Spring constants (omega = stiffness, zeta = damping ratio).
constexpr qreal kSlideOmega = 16.0;
constexpr qreal kSlideZeta = 1.0;
constexpr qreal kSagOmega = 11.0;
constexpr qreal kSagZeta = 0.28;
constexpr qreal kCardOmega = 17.0;
constexpr qreal kCardZeta = 0.82;
constexpr qreal kSwingOmega = 7.0;
constexpr qreal kSwingZeta = 0.16;
constexpr qreal kDropOmega = 15.0;
constexpr qreal kDropZeta = 0.55;

void springStep(qreal& pos,
                qreal& vel,
                qreal target,
                qreal omega,
                qreal zeta,
                qreal dt)
{
    if (dt <= 0.0) {
        pos = target;
        vel = 0.0;
        return;
    }
    const qreal accel =
      (target - pos) * omega * omega - 2.0 * zeta * omega * vel;
    vel += accel * dt;
    pos += vel * dt;
}

bool springSettled(qreal pos, qreal vel, qreal target)
{
    return std::abs(target - pos) < 0.08 && std::abs(vel) < 0.35;
}

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}
} // namespace

RopeWindow* RopeWindow::instance()
{
    static RopeWindow* window = new RopeWindow();
    return window;
}

RopeWindow::RopeWindow(QWidget* parent)
  : QWidget(parent)
{
    // Tool window: no taskbar entry, no Alt-Tab entry. DoesNotAcceptFocus keeps
    // the rope from stealing the foreground when it slides in.
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint |
                   Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setMouseTracking(true);
    setCursor(Qt::ArrowCursor);

    connect(&UiTheme::instance(), &UiTheme::changed, this, [this] { update(); });
    initNoteControls();
    m_frameTimer = new QTimer(this);
    m_frameTimer->setTimerType(Qt::PreciseTimer);
    m_frameTimer->setInterval(kFrameMs);
    connect(m_frameTimer, &QTimer::timeout, this, [this]() {
        const qreal dt =
          std::min<qreal>(0.05, m_clock.elapsed() / 1000.0);
        m_clock.restart();
        if (dt <= 0.0) {
            return;
        }
        stepAnimation(dt);
        update();
        stopAnimationIfIdle();
    });

    m_edgeTimer = new QTimer(this);
    m_edgeTimer->setInterval(kEdgePollMs);
    connect(m_edgeTimer, &QTimer::timeout, this, &RopeWindow::tick);
    m_edgeTimer->start();

    m_clickTimer = new QTimer(this);
    m_clickTimer->setSingleShot(true);
    m_clickTimer->setTimerType(Qt::PreciseTimer);
    connect(m_clickTimer, &QTimer::timeout, this, [this]() {
        if (m_pendingClickId.isEmpty()) {
            return;
        }
        const QString id = m_pendingClickId;
        m_pendingClickId.clear();
        if (RopeStore::instance().findNote(id)) {
            editNote(id);
        } else if (RopeStore::instance().find(id)) {
            emit shotActivated(id);
        }
    });

    RopeStore::instance().addListener([this]() { refresh(); });
}

bool RopeWindow::applySettings()
{
    ConfigHandler config;
    const bool enabled =
      config.value(QStringLiteral("ropeEnabled")).toBool();
    m_enabled = enabled;
    if (!enabled) {
        m_clickTimer->stop();
        m_pendingClickId.clear();
        if (m_editor) {
            m_editor->finish();
        }
        m_cards.clear();
        m_revealed = false;
        m_slide = 1.0;
        m_slideTarget = 1.0;
        m_frameTimer->stop();
        if (isVisible()) {
            hide();
        }
        return false;
    }

    // The rope may have been switched on after the manifest was last read.
    RopeStore::instance().reload();
    if (!isVisible()) {
        show();
    }
    // Park it above the screen: visible to Windows, out of sight for the user.
    m_slide = 1.0;
    m_slideTarget = 1.0;
    m_lastGeometryY = INT_MIN;
    updateGeometryForScreen();
    applyClickThrough(true);
    refresh();
    AiLog::info(
      QStringLiteral("rope: enabled, %1 cards, geometry %2,%3 %4x%5")
        .arg(m_cards.size())
        .arg(x())
        .arg(y())
        .arg(width())
        .arg(height()));
    return true;
}

QScreen* RopeWindow::targetScreen()
{
    if (m_screen != nullptr) {
        return m_screen;
    }
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (screen == nullptr) {
        screen = QGuiApplication::primaryScreen();
    }
    return screen;
}

void RopeWindow::updateGeometryForScreen()
{
    QScreen* screen = targetScreen();
    if (screen == nullptr) {
        return;
    }
    m_screen = screen;
    const QRect area = screen->geometry();
    const int parkedY = area.top() - kStripHeight;
    const int y = parkedY + qRound(kStripHeight * (1.0 - m_slide));
    // Only touch the HWND when the row actually moved: a per-frame setGeometry
    // would spam SetWindowPos and tear the compositor for no visible gain.
    if (y == m_lastGeometryY && width() == area.width()) {
        return;
    }
    m_lastGeometryY = y;
    setGeometry(area.left(), y, area.width(), kStripHeight);
}

void RopeWindow::applyClickThrough(bool clickThrough)
{
    if (m_clickThrough == clickThrough) {
        return;
    }
    m_clickThrough = clickThrough;
#if defined(Q_OS_WIN)
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    if (hwnd == nullptr) {
        return;
    }
    LONG_PTR style = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
    if (clickThrough) {
        style |= WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    } else {
        style &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT);
        style |= WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    }
    SetWindowLongPtr(hwnd, GWL_EXSTYLE, style);
#else
    setAttribute(Qt::WA_TransparentForMouseEvents, clickThrough);
#endif
}

void RopeWindow::refresh()
{
    if (!m_enabled) {
        return;
    }
    rebuildCards();
    layoutCards(false);
    m_ropeSag =
      kSagBase +
      std::min(kSagCardCap, static_cast<qreal>(m_cards.size())) * kSagPerCard;
    m_sagVel = 0.0;
    // Cards are laid out before the animation ever runs, so their hit rects
    // have to be primed here; otherwise the first click on a fresh card misses.
    for (int i = 0; i < m_cards.size(); ++i) {
        Card& card = m_cards[i];
        const int margin =
          qRound(std::abs(std::sin(qDegreesToRadians(card.tilt))) *
                 card.body.height() / 2.0) +
          8;
        card.hitRect = cardRect(i).adjusted(-margin, -margin, margin, margin);
    }
    positionNoteControls();
    if (m_revealed) {
        startAnimation();
        update();
    }
}

void RopeWindow::rebuildCards()
{
    const auto& store = RopeStore::instance();
    QHash<QString, Card> existing;
    for (const Card& card : m_cards) {
        existing.insert(card.id, card);
    }

    QList<Card> rebuilt;
    rebuilt.reserve(store.shots().size() + store.notes().size());
    auto cardFor = [&existing](const auto& entry) {
        Card card = existing.value(entry.id);
        if (card.id.isEmpty()) {
            card.id = entry.id;
            card.opacity = 0.0;
            card.drop = -36.0;
            card.swingVel = 2.5;
        }
        card.created = entry.created;
        card.tilt = entry.tilt;
        return card;
    };
    const auto bounds = RopeStore::thumbnailBounds();
    for (const auto& shot : store.shots()) {
        Card card = cardFor(shot);
        card.thumb = store.thumbnail(shot, bounds.width(), bounds.height());
        if (!card.thumb.isNull()) {
            card.body = QRect(0, 0, card.thumb.width() + kCardPadding * 2,
                              card.thumb.height() + kCardPadding * 2);
            rebuilt.append(card);
        }
    }
    for (const auto& note : store.notes()) {
        Card card = cardFor(note);
        prepareNote(card, note);
        rebuilt.append(card);
    }
    std::stable_sort(rebuilt.begin(), rebuilt.end(), [](const Card& a, const Card& b) {
        return a.created < b.created;
    });
    m_cards = std::move(rebuilt);
    m_hoverIndex = -1;
    m_pressedIndex = -1;
    // A note autosave can rebuild the row while a single click is pending.
    // Its stable ID is still valid. Old indices must be discarded.
    clearDeleteButton();
}

void RopeWindow::layoutCards(bool immediately)
{
    const int count = m_cards.size();
    if (count == 0) {
        m_scrollTarget = 0.0;
        return;
    }
    const qreal viewWidth = width() - kEdgeInset * 2.0;
    const qreal contentWidth = count * kCardGap + kNoteSlot;
    const qreal start = contentWidth <= viewWidth
                          ? kEdgeInset + (viewWidth - contentWidth) / 2.0
                          : kEdgeInset;
    for (int i = 0; i < count; ++i) {
        Card& card = m_cards[i];
        card.xTarget = start + i * kCardGap + kCardGap / 2.0;
        if (immediately || !card.placed) {
            card.x = card.xTarget;
            card.xVel = 0.0;
            card.placed = true;
        }
    }
    m_scrollTarget = std::clamp(m_scrollTarget, 0.0, maxScroll());
}

qreal RopeWindow::maxScroll() const
{
    const qreal content = m_cards.size() * qreal(kCardGap) + kNoteSlot;
    return std::max<qreal>(0, content - (width() - 2 * kEdgeInset));
}

void RopeWindow::positionNoteControls()
{
    const qreal center = m_cards.isEmpty()
      ? width() / 2.
      : m_cards.last().x - m_scroll + (kCardGap + kNoteSlot) / 2.;
    m_addNote->move(qRound(center - m_addNote->width() / 2.),
                    qRound(ropeYAt(center)) + kCardTopOffset);
}

qreal RopeWindow::currentSag() const
{
    return kSagBase +
           std::min(kSagCardCap, static_cast<qreal>(m_cards.size())) *
             kSagPerCard;
}

qreal RopeWindow::ropeYAt(qreal x) const
{
    const qreal width_ = std::max<qreal>(1.0, width() - kEdgeInset * 2.0);
    const qreal t = std::clamp((x - kEdgeInset) / width_, 0.0, 1.0);
    // Quadratic bezier with the control point pulled down by 2 * sag.
    const qreal oneMinus = 1.0 - t;
    return kRopeTop + 2.0 * m_ropeSag * oneMinus * t * 2.0;
}

void RopeWindow::reveal(bool shown, bool pin, int peekMs)
{
    if (shown && m_captureActive) {
        return;
    }
    if (!m_enabled) {
        return;
    }
    updateGeometryForScreen();
    if (shown && !isVisible()) {
        show();
    }
    m_revealed = shown;
    m_pinned = pin;
    m_peekUntil = peekMs > 0 ? nowMs() + peekMs : 0;
    m_slideTarget = shown ? 0.0 : 1.0;
    m_awaySince = 0;
    m_edgeSince = 0;
    if (shown) {
        // A fresh reveal re-centres the row: the newest card must be visible.
        layoutCards(false);
        m_scrollTarget = maxScroll();
    }
    applyClickThrough(!shown);
    startAnimation();
}

void RopeWindow::toggle()
{
    reveal(!m_revealed);
}

void RopeWindow::setCaptureActive(bool active)
{
    m_captureActive = active;
    if (active && m_revealed) {
        reveal(false);
    }
    if (!active && m_enabled) {
        updateGeometryForScreen();
    }
}

bool RopeWindow::acceptsDrop(const QPoint& globalPos)
{
    if (!m_enabled) {
        return false;
    }
    QScreen* screen = targetScreen();
    if (screen == nullptr) {
        return false;
    }
    const QRect area = screen->geometry();
    const int bandBottom = area.top() + kStripHeight;
    return globalPos.y() >= area.top() - 40 && globalPos.y() <= bandBottom &&
           globalPos.x() >= area.left() && globalPos.x() < area.right();
}

void RopeWindow::landNewShot(const QString& id,
                             const QRect& fromRect,
                             const QImage& source,
                             QWidget* hideWhenStarting)
{
    if (!m_enabled) {
        return;
    }
    reveal(true, false, 1600);
    for (int i = 0; i < m_cards.size(); ++i) {
        Card& card = m_cards[i];
        if (card.id != id) {
            continue;
        }
        // Fly the picture from where it was captured into the card it becomes.
        // The target is computed for the fully revealed strip: the window is
        // still sliding down at this instant, so geometry() is not final yet.
        const bool animate = UiTheme::animationsEnabled();
        if (!animate && hideWhenStarting) {
            hideWhenStarting->hide();
        }
        if (!fromRect.isEmpty() && m_screen != nullptr && animate) {
            const QRect area = m_screen->geometry();
            const QRect local = cardRect(i);
            const QRect target(area.left() + local.x(),
                               area.top() + local.y(),
                               local.width(),
                               local.height());
            RopeFlight::instance()->start(
              source, fromRect, target, card.tilt, hideWhenStarting);
        }
        card.drop = 0.0;
        card.dropVel = 0.0;
        card.swingVel += 3.2;
        m_ropeSag += 3.0; // the line bounces when something lands on it
        break;
    }
    startAnimation();
}

int RopeWindow::indexAt(const QPoint& localPos) const
{
    for (int i = m_cards.size() - 1; i >= 0; --i) {
        if (m_cards.at(i).hitRect.contains(localPos)) {
            return i;
        }
    }
    return -1;
}

QRect RopeWindow::cardRect(int index) const
{
    if (index < 0 || index >= m_cards.size()) {
        return QRect();
    }
    const Card& card = m_cards.at(index);
    const qreal centerX = card.x - m_scroll;
    const qreal top = ropeYAt(centerX) + kCardTopOffset + card.drop;
    return QRect(qRound(centerX - card.body.width() / 2.0),
                 qRound(top),
                 card.body.width(),
                 card.body.height());
}

void RopeWindow::stepAnimation(qreal dt)
{
    springStep(m_slide, m_slideVel, m_slideTarget, kSlideOmega, kSlideZeta, dt);
    if (springSettled(m_slide, m_slideVel, m_slideTarget)) {
        m_slide = m_slideTarget;
        m_slideVel = 0.0;
    }
    updateGeometryForScreen();

    springStep(m_ropeSag, m_sagVel, currentSag(), kSagOmega, kSagZeta, dt);

    springStep(m_scroll, m_scrollVel, m_scrollTarget, kCardOmega, kCardZeta, dt);

    for (int i = 0; i < m_cards.size(); ++i) {
        Card& card = m_cards[i];
        springStep(card.x, card.xVel, card.xTarget, kCardOmega, kCardZeta, dt);
        springStep(card.drop, card.dropVel, 0.0, kDropOmega, kDropZeta, dt);
        springStep(card.swing, card.swingVel, 0.0, kSwingOmega, kSwingZeta, dt);
        const qreal scaleTarget =
          (m_pressedIndex == i) ? 0.96 : (m_hoverIndex == i ? 1.035 : 1.0);
        springStep(card.scale, card.scaleVel, scaleTarget, 20.0, 0.9, dt);
        if (dt <= 0.0) {
            card.opacity = 1.0;
        } else if (card.opacity < 1.0) {
            card.opacity = std::min<qreal>(1.0, card.opacity + dt / 0.16);
        }
    }
    positionNoteControls();
    // Hit rects depend on the animation state, so refresh them after stepping.
    for (int i = 0; i < m_cards.size(); ++i) {
        Card& card = m_cards[i];
        const int margin =
          qRound(std::abs(std::sin(qDegreesToRadians(card.tilt + card.swing))) *
                 card.body.height() / 2.0) +
          8;
        card.hitRect = cardRect(i).adjusted(-margin, -margin, margin, margin);
    }
}

void RopeWindow::stopAnimationIfIdle()
{
    bool busy = !springSettled(m_slide, m_slideVel, m_slideTarget) ||
                !springSettled(m_ropeSag, m_sagVel, currentSag()) ||
                !springSettled(m_scroll, m_scrollVel, m_scrollTarget);
    for (int i = 0; i < m_cards.size(); ++i) {
        const auto& card = m_cards.at(i);
        const qreal scaleTarget = m_pressedIndex == i ? 0.96 : (m_hoverIndex == i ? 1.035 : 1.0);
        if (std::abs(card.scale - scaleTarget) > 0.001 ||
            std::abs(card.scaleVel) > 0.015 ||
            !springSettled(card.x, card.xVel, card.xTarget) ||
            !springSettled(card.drop, card.dropVel, 0.0) ||
            !springSettled(card.swing, card.swingVel, 0.0) ||
            card.opacity < 1.0) {
            busy = true;
            break;
        }
    }
    if (!busy) {
        m_frameTimer->stop();
    }
}

void RopeWindow::startAnimation()
{
    if (!UiTheme::animationsEnabled()) {
        m_frameTimer->stop();
        stepAnimation(0);
        update();
        return;
    }
    if (!m_frameTimer->isActive()) {
        m_clock.restart();
        m_frameTimer->start();
    }
}

void RopeWindow::tick()
{
    if (!m_enabled) {
        return;
    }
    QScreen* screen = targetScreen();
    if (screen == nullptr) {
        return;
    }
    const QRect area = screen->geometry();
    const QPoint cursor = QCursor::pos();

    const bool nearTop = cursor.y() >= area.top() &&
                         cursor.y() <= area.top() + 2 &&
                         cursor.x() >= area.left() &&
                         cursor.x() < area.right();

    if (nearTop && !m_revealed && !m_captureActive) {
        if (m_edgeSince == 0) {
            m_edgeSince = nowMs();
            AiLog::info(QStringLiteral("rope: cursor on the top edge, arming"));
        } else if (nowMs() - m_edgeSince >= kEdgeDwellMs) {
            AiLog::info(QStringLiteral("rope: revealing after dwell"));
            reveal(true);
        }
    } else if (!nearTop) {
        m_edgeSince = 0;
    }

    // "Inside" is the whole strip, not just a card: the mouse resting on the
    // top edge sits in the empty band below the line and must keep the rope
    // down. Only actually leaving the strip starts the 1200 ms hide timer.
    bool inside = false;
    if (m_revealed) {
        inside = geometry().contains(cursor);
    }

    if (inside || m_pinned || nowMs() < m_peekUntil ||
        m_undoTimer->isActive() || m_feedbackTimer->isActive()) {
        m_awaySince = 0;
    } else if (m_revealed) {
        if (m_awaySince == 0) {
            m_awaySince = nowMs();
        } else if (nowMs() - m_awaySince >= kAwayHideMs) {
            reveal(false);
        }
    }

    // Click-through: only the cards (and the delete pill hanging under one of
    // them) should swallow a click.
    if (m_revealed) {
        const QPoint local = cursor - geometry().topLeft();
        const bool blocked =
          indexAt(local) >= 0 || m_addNote->geometry().contains(local) ||
          (m_undoButton->isVisible() && m_undoButton->geometry().contains(local)) ||
          (m_menuIndex >= 0 && deleteButtonRect().contains(local));
        applyClickThrough(!blocked);
    } else {
        applyClickThrough(true);
        clearDeleteButton();
    }
}

void RopeWindow::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event)
    if (m_cards.isEmpty() && !m_revealed) {
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    drawRope(painter);
    for (int i = 0; i < m_cards.size(); ++i) {
        drawCard(painter, m_cards.at(i), i);
    }
    // After every card: a neighbouring print leans over the button otherwise.
    if (m_menuIndex >= 0) {
        drawDeleteButton(painter);
    }
}

void RopeWindow::drawRope(QPainter& painter) const
{
    const qreal left = kEdgeInset - 10.0;
    const qreal right = width() - kEdgeInset + 10.0;
    if (right <= left) {
        return;
    }
    QPainterPath path;
    path.moveTo(left, kRopeTop);
    path.quadTo((left + right) / 2.0,
                kRopeTop + 2.0 * m_ropeSag,
                right,
                kRopeTop);

    painter.save();
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(0, 0, 0, 12), 3.0, Qt::SolidLine, Qt::RoundCap));
    painter.translate(0, 1.5);
    painter.drawPath(path);
    painter.translate(0, -1.5);
    painter.setPen(QPen(QColor(0xD2, 0xD2, 0xD0), 1.6, Qt::SolidLine, Qt::RoundCap));
    painter.drawPath(path);
    painter.restore();

    const int x = m_addNote->geometry().center().x();
    painter.save();
    painter.setOpacity(1.);
    painter.setPen(QPen(QColor(190, 190, 190), 1.5));
    painter.drawLine(x, qRound(ropeYAt(x)), x, m_addNote->y());
    painter.restore();
    if (m_cards.isEmpty()) {
        const QString hint = tr("Add a note with + or hang a screenshot here");
        QFont font = painter.font();
        font.setPixelSize(12);
        painter.save();
        painter.setFont(font);
        const QFontMetrics metrics(font);
        const int textWidth = metrics.horizontalAdvance(hint);
        const QRectF pill((width() - textWidth) / 2.0 - 18.0,
                          m_addNote->geometry().bottom() + 14.,
                          textWidth + 36.0,
                          28.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(24, 24, 27, 168));
        painter.drawRoundedRect(pill, 14.0, 14.0);
        painter.setPen(QColor(255, 255, 255, 226));
        painter.drawText(pill, Qt::AlignCenter, hint);
        painter.restore();
    }
}

void RopeWindow::drawClip(QPainter& painter,
                          const QRectF& rect,
                          qreal openAmount) const
{
    painter.save();
    painter.translate(rect.topLeft());

    // Back jaw.
    painter.setPen(QPen(QColor(0xB4, 0xB3, 0xA9), 0.6));
    painter.setBrush(QColor(0xCF, 0xCE, 0xC4));
    painter.drawRoundedRect(QRectF(4.5, 1.0, 8.0, 28.0), 3.0, 3.0);

    // Front jaw, tilts open a few degrees when hovered.
    painter.save();
    if (openAmount > 0.01) {
        painter.translate(rect.width() / 2.0, 4.0);
        painter.rotate(6.0 * openAmount);
        painter.translate(-rect.width() / 2.0, -4.0);
    }
    QLinearGradient finish(3.0, 0.0, 12.5, 9.0);
    finish.setColorAt(0.0, QColor(0xF2, 0xF1, 0xEA));
    finish.setColorAt(0.55, QColor(0xE2, 0xE1, 0xD8));
    finish.setColorAt(1.0, QColor(0xCE, 0xCD, 0xC3));
    painter.setBrush(finish);
    painter.setPen(QPen(QColor(0xB4, 0xB3, 0xA9), 0.6));
    painter.drawRoundedRect(QRectF(3.0, 0.0, 9.5, 30.0), 3.0, 3.0);
    painter.setPen(QPen(QColor(0xFF, 0xFF, 0xFF, 140), 0.6));
    painter.drawLine(QPointF(4.2, 3.5), QPointF(4.2, 26.5));
    painter.restore();

    // Hinge.
    painter.setBrush(QColor(0xE6, 0xE5, 0xDD));
    painter.setPen(QPen(QColor(0xB4, 0xB3, 0xA9), 0.6));
    painter.drawEllipse(QRectF(11.2, 12.4, 2.8, 3.2));

    painter.restore();
}

void RopeWindow::drawCard(QPainter& painter, const Card& card, int index) const
{
    if (card.opacity <= 0.01) {
        return;
    }
    const qreal centerX = card.x - m_scroll;
    if (centerX < -kCardGap || centerX > width() + kCardGap) {
        return;
    }
    const qreal top = ropeYAt(centerX) + kCardTopOffset + card.drop;
    const qreal bodyWidth = card.body.width();
    const qreal bodyHeight = card.body.height();

    painter.save();
    painter.setOpacity(card.opacity);
    painter.translate(centerX, top + 6.0);
    painter.rotate(card.tilt + card.swing);
    painter.scale(card.scale, card.scale);
    painter.translate(-bodyWidth / 2.0, -6.0);

    // Print shadow: three stacked strokes read as a soft drop without a
    // separate offscreen buffer.
    painter.setPen(Qt::NoPen);
    for (int i = 3; i >= 1; --i) {
        painter.setBrush(QColor(0, 0, 0, 5 + i * 4));
        painter.drawRoundedRect(
          QRectF(-i * 0.5, i * 1.2, bodyWidth + i, bodyHeight + i), 11.0, 11.0);
    }

    // Preserve the image colours. Only tint the mount.
    const bool hovered = m_hoverIndex == index || m_pressedIndex == index;
    const auto& theme = UiTheme::instance();
    QLinearGradient mount(0, 0, 0, bodyHeight);
    if (card.isNote()) {
        mount.setColorAt(0, UiTheme::blend(theme.panel, theme.main, theme.dark ? .24 : .16));
        mount.setColorAt(1, UiTheme::blend(theme.panel, theme.main, .04));
    } else {
        mount.setColorAt(0, UiTheme::blend(theme.panel, Qt::white, .14));
        mount.setColorAt(1, theme.panel);
    }
    painter.setBrush(mount);
    painter.setPen(hovered ? QPen(theme.accent, 2.0) : QPen(theme.border, 0.9));
    painter.drawRoundedRect(QRectF(0, 0, bodyWidth, bodyHeight), 12.0, 12.0);

    if (card.isNote()) {
        drawNote(painter, card);
    } else if (!card.thumb.isNull()) {
        const QRectF target(kCardPadding,
                            kCardPadding,
                            bodyWidth - kCardPadding * 2.0,
                            bodyHeight - kCardPadding * 2.0);
        QPainterPath clip;
        clip.addRoundedRect(target, 7.5, 7.5);
        painter.save();
        painter.setClipPath(clip);
        painter.drawPixmap(target, card.thumb, QRectF(card.thumb.rect()));
        painter.restore();
    }

    // Clothes clip, straddling the top edge.
    const qreal clipX = (bodyWidth - kClipWidth) / 2.0;
    const qreal openAmount = (m_hoverIndex == index) ? 1.0 : 0.0;
    drawClip(painter, QRectF(clipX, -kClipHeight + 8.0, kClipWidth, kClipHeight), openAmount);

    painter.restore();
}

QRect RopeWindow::deleteButtonRect() const
{
    if (m_menuIndex < 0 || m_menuIndex >= m_cards.size()) {
        return QRect();
    }
    const QRect body = cardRect(m_menuIndex);
    if (body.isEmpty() || !body.intersects(rect())) {
        return QRect();
    }
    int x = body.center().x() - kDeleteButtonW / 2;
    x = std::clamp(x, 2, std::max(2, width() - kDeleteButtonW - 2));
    int y = body.bottom() + 1 + kDeleteButtonGap;
    // A tall print near the bottom edge must not push the pill out of the
    // strip, where it could neither be seen nor clicked.
    y = std::min(y, height() - kDeleteButtonH - 4);
    return QRect(x, y, kDeleteButtonW, kDeleteButtonH);
}

void RopeWindow::drawDeleteButton(QPainter& painter) const
{
    const QRect rect = deleteButtonRect();
    if (rect.isEmpty()) {
        return;
    }
    // The cards above run through save()/restore() too, but a card that is
    // still fading in leaves the shared painter at a non-default opacity, and
    // the pill silently turns invisible at 0 alpha (measured, not guessed).
    painter.save();
    painter.setOpacity(1.0);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 30));
    painter.drawRoundedRect(QRectF(rect).translated(0, 1.2), 13.0, 13.0);
    painter.setBrush(m_deleteHovered ? QColor(0xD1, 0x36, 0x3C)
                                     : QColor(0xE5, 0x48, 0x4D));
    painter.setPen(QPen(QColor(255, 255, 255, 70), 1.0));
    painter.drawRoundedRect(
      QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5), 13.0, 13.0);
    QFont font = painter.font();
    font.setPixelSize(12);
    font.setBold(true);
    painter.setFont(font);
    painter.setPen(QColor(255, 255, 255, 238));
    painter.drawText(rect, Qt::AlignCenter, tr("删除"));
    painter.restore();
}

void RopeWindow::clearDeleteButton()
{
    if (m_menuIndex < 0 && !m_deleteHovered) {
        return;
    }
    m_menuIndex = -1;
    m_deleteHovered = false;
    if (m_undoTimer->isActive() && !m_feedbackTimer->isActive()) {
        m_undoButton->show();
    }
    update();
}

void RopeWindow::mousePressEvent(QMouseEvent* event)
{
    const QPoint local = event->position().toPoint();

    m_clickTimer->stop();
    m_pendingClickId.clear();
    // Right click: drop the delete pill under that card, or put it away when
    // the click lands on the line itself.
    if (event->button() == Qt::RightButton) {
        const int index = indexAt(local);
        if (index >= 0) {
            m_menuIndex = (m_menuIndex == index) ? -1 : index;
            m_deleteHovered = false;
            // Do not let a status pill intercept the next deletion.
            m_feedbackTimer->stop();
            m_feedback->hide();
            m_undoButton->setVisible(m_menuIndex < 0 && m_undoTimer->isActive());
            AiLog::info(QStringLiteral("rope: delete pill %1 for %2")
                          .arg(m_menuIndex >= 0 ? "shown" : "hidden",
                               m_menuIndex >= 0 ? m_cards.at(index).id
                                                : QString()));
            update();
        } else {
            clearDeleteButton();
        }
        event->accept();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }

    // Tested before the cards: the pill hangs below the print, so a card near
    // the bottom of the strip can overlap it.
    if (m_menuIndex >= 0 && deleteButtonRect().contains(local)) {
        const QString id = m_cards.at(m_menuIndex).id;
        clearDeleteButton();
        AiLog::info(QStringLiteral("rope: delete requested for %1").arg(id));
        // Emitting rebuilds m_cards, so nothing below may touch it any more.
        if (RopeStore::instance().findNote(id)) {
            deleteNote(id);
        } else {
            emit shotDeleteRequested(id, true);
        }
        return;
    }
    if (m_menuIndex >= 0) {
        clearDeleteButton();
    }

    m_pressedIndex = indexAt(local);
    m_pressPos = event->globalPosition().toPoint();
    m_dragging = false;
    if (m_pressedIndex >= 0) {
        startAnimation();
    }
}

void RopeWindow::mouseMoveEvent(QMouseEvent* event)
{
    const QPoint local = event->position().toPoint();
    const bool overDelete =
      m_menuIndex >= 0 && deleteButtonRect().contains(local);
    const int hovered = indexAt(local);
    const bool cardChanged = hovered != m_hoverIndex;
    const bool hoverChanged = overDelete != m_deleteHovered;
    m_deleteHovered = overDelete;
    m_hoverIndex = hovered;
    if (cardChanged || hoverChanged) {
        setCursor((hovered >= 0 || overDelete) ? Qt::PointingHandCursor
                                               : Qt::ArrowCursor);
        if (cardChanged) {
            startAnimation();
        }
        update();
    }

    if (m_pressedIndex < 0 || m_dragging ||
        !(event->buttons() & Qt::LeftButton)) {
        return;
    }
    if ((event->globalPosition().toPoint() - m_pressPos).manhattanLength() <
        QApplication::startDragDistance()) {
        return;
    }

    const int index = m_pressedIndex;
    m_dragging = true;
    m_pressedIndex = -1;
    if (index < 0 || index >= m_cards.size()) {
        return;
    }
    if (m_cards.at(index).isNote()) {
        startAnimation();
        return;
    }
    const RopeShot* shot = RopeStore::instance().find(m_cards.at(index).id);
    if (shot == nullptr) {
        return;
    }

    // Offer both flavours: chat windows take image/png, file managers take the
    // uri-list. Either way the user gets the picture where they dropped it.
    auto* mime = new QMimeData();
    mime->setUrls({ QUrl::fromLocalFile(shot->path) });
    const QImage full(shot->path);
    if (!full.isNull()) {
        mime->setImageData(full);
    }
    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    const QPixmap preview = m_cards.at(index).thumb;
    if (!preview.isNull()) {
        drag->setPixmap(preview);
        drag->setHotSpot(QPoint(preview.width() / 2, preview.height() / 2));
    }
    m_cards[index].busy = true;
    drag->exec(Qt::CopyAction | Qt::MoveAction);
    if (index < m_cards.size()) {
        m_cards[index].busy = false;
    }
    m_hoverIndex = -1;
    startAnimation();
}

void RopeWindow::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    const int released = indexAt(event->position().toPoint());
    const bool sameCard = released >= 0 && released == m_pressedIndex &&
                          !m_dragging;
    m_pressedIndex = -1;
    if (!sameCard) {
        return;
    }
    // Single click opens the picture; a second click within the system double
    // click interval turns into "copy". Waiting here is the only way to tell
    // them apart without firing both.
    m_pendingClickId = m_cards.at(released).id;
    m_clickTimer->start(m_cards.at(released).isNote()
                          ? QApplication::doubleClickInterval()
                          : kDoubleClickGraceMs);
    startAnimation();
}

void RopeWindow::mouseDoubleClickEvent(QMouseEvent* event)
{
    const int index = indexAt(event->position().toPoint());
    if (index < 0 || event->button() != Qt::LeftButton) {
        QWidget::mouseDoubleClickEvent(event);
        return;
    }
    m_clickTimer->stop();
    m_pendingClickId.clear();
    m_pressedIndex = -1;
    const QString id = m_cards.at(index).id;
    m_cards[index].swingVel += 3.0;
    if (const auto* note = RopeStore::instance().findNote(id)) {
        emit noteCopyRequested(note->text);
        feedback(tr("Note copied"));
    } else {
        emit shotCopyRequested(id);
    }
    startAnimation();
}

void RopeWindow::wheelEvent(QWheelEvent* event)
{
    if (m_cards.isEmpty()) {
        return;
    }
    const qreal delta = event->angleDelta().y() / 120.0 * (kCardGap * 0.6);
    m_scrollTarget = std::clamp(m_scrollTarget - delta, 0.0, maxScroll());
    startAnimation();
    event->accept();
}

void RopeWindow::enterEvent(QEnterEvent* event)
{
    Q_UNUSED(event)
    m_awaySince = 0;
}

void RopeWindow::leaveEvent(QEvent* event)
{
    Q_UNUSED(event)
    m_hoverIndex = -1;
    setCursor(Qt::ArrowCursor);
    m_awaySince = nowMs();
}
