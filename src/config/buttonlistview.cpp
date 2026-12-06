// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "buttonlistview.h"
#include "tools/toolfactory.h"
#include "utils/confighandler.h"

#include <QApplication>
#include <QHoverEvent>
#include <QListWidgetItem>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QScrollBar>
#include <QSet>

namespace {
// Distance the cursor has to travel before a press turns into a reorder drag.
int dragThreshold()
{
    return qMax(QApplication::startDragDistance(), 6);
}

// Draw the icon the way the capture toolbar draws that button: a filled
// circle in the main UI colour with the glyph in the contrast colour. The tool
// only knows black/white glyphs, so the tint is applied here.
QPixmap toolPreviewIcon(CaptureTool* tool,
                        const QColor& mainColor,
                        const QColor& glyphColor)
{
    constexpr int kSide = 20;
    constexpr int kGlyph = 14;

    QPixmap out(kSide * 2, kSide * 2);
    out.setDevicePixelRatio(2.0);
    out.fill(Qt::transparent);

    QPainter painter(&out);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(mainColor);
    painter.drawEllipse(QRectF(0, 0, kSide, kSide));

    const QPixmap glyph = tool->icon(mainColor, true).pixmap(kGlyph, kGlyph);
    if (!glyph.isNull()) {
        QPixmap tinted(glyph.size());
        // Same rule as the capture toolbar: the ratio has to be set before
        // painting, or a high-DPI glyph is drawn at its logical size into the
        // top-left quarter of the canvas.
        tinted.setDevicePixelRatio(glyph.devicePixelRatio());
        tinted.fill(Qt::transparent);
        QPainter tintPainter(&tinted);
        tintPainter.drawPixmap(0, 0, glyph);
        tintPainter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        tintPainter.fillRect(
          QRect(QPoint(0, 0), tinted.size() / tinted.devicePixelRatio()),
          glyphColor);
        tintPainter.end();
        painter.drawPixmap(QPointF((kSide - kGlyph) / 2.0,
                                   (kSide - kGlyph) / 2.0),
                           tinted);
    }
    return out;
}
} // namespace

ButtonListView::ButtonListView(QWidget* parent)
  : QListWidget(parent)
{
    setMouseTracking(true);
    setFlow(QListWidget::TopToBottom);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);

    // Rows are only ever ticked or dragged; nothing here is keyboard driven.
    // A focused item view automatically makes its first row current, and the
    // style then paints a focus ring around it (a pink box filled with the
    // system highlight colour on this machine). Keeping the list out of the
    // focus chain, and keeping clicks from making a row current, removes both
    // halves of that box.
    setFocusPolicy(Qt::NoFocus);
    setSelectionMode(QAbstractItemView::NoSelection);

    // Filled in for real by refreshIcons(); this only avoids an invalid brush
    // if a repaint sneaks in before the first colour refresh.
    m_hoverColor = ConfigHandler().contrastUiColor();
    m_hoverColor.setAlpha(34);

    initButtonList();
    updateComponents();
    connect(
      this, &QListWidget::itemClicked, this, &ButtonListView::reverseItemCheck);
    // Ticking the check box itself changes the state natively (Qt's item
    // delegate does that); keep the config in sync with that path too.
    connect(this,
            &QListWidget::itemChanged,
            this,
            [this](QListWidgetItem*) {
                if (!m_applyingOrder && !m_dragging) {
                    syncOrderFromView();
                }
            });
}

QListWidgetItem* ButtonListView::createRow(CaptureTool::Type type,
                                           bool checked)
{
    ToolFactory factory;
    CaptureTool* tool = factory.CreateTool(type);

    auto* item = new QListWidgetItem();
    // Preview the real toolbar: filled with the main colour, glyph in the
    // contrast colour. The old code asked the tool for a monochrome glyph
    // picked from the list background, so every row stayed black and white.
    item->setIcon(toolPreviewIcon(tool,
                                  ConfigHandler().uiColor(),
                                  ConfigHandler().contrastUiColor()));
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable |
                   Qt::ItemIsUserCheckable);
    item->setForeground(this->palette().color(QWidget::foregroundRole()));
    item->setText(tool->name());
    item->setToolTip(tool->description());
    item->setData(Qt::UserRole, static_cast<int>(type));
    item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
    tool->deleteLater();

    addItem(item);
    return item;
}

void ButtonListView::initButtonList()
{
    for (const CaptureTool::Type t :
         CaptureToolButton::getIterableButtonTypes()) {
        createRow(t, false);
    }
}

QList<int> ButtonListView::currentRowOrder() const
{
    QList<int> order;
    order.reserve(count());
    for (int i = 0; i < count(); ++i) {
        order << item(i)->data(Qt::UserRole).toInt();
    }
    return order;
}

void ButtonListView::refreshIcons()
{
    const QColor mainColor = ConfigHandler().uiColor();
    // A wash of the contrast (ink) colour, not of the main colour: the row
    // icons are filled with the main colour and would vanish into their own
    // tint on hover.
    m_hoverColor = ConfigHandler().contrastUiColor();
    m_hoverColor.setAlpha(34);
    viewport()->update();
    const QColor glyphColor = ConfigHandler().contrastUiColor();
    ToolFactory factory;
    for (int i = 0; i < count(); ++i) {
        auto* row = item(i);
        const auto type = static_cast<CaptureTool::Type>(
          row->data(Qt::UserRole).toInt());
        CaptureTool* tool = factory.CreateTool(type);
        row->setIcon(toolPreviewIcon(tool, mainColor, glyphColor));
        tool->deleteLater();
    }
}

void ButtonListView::updateActiveButtons(QListWidgetItem* item)
{
    Q_UNUSED(item)
    syncOrderFromView();
}

void ButtonListView::syncOrderFromView()
{
    if (m_applyingOrder) {
        return;
    }

    QList<CaptureTool::Type> order;
    for (int i = 0; i < count(); ++i) {
        auto* row = item(i);
        if (row->checkState() != Qt::Checked) {
            continue;
        }
        order << static_cast<CaptureTool::Type>(
          row->data(Qt::UserRole).toInt());
    }

    if (order == m_listButtons) {
        return;
    }
    m_listButtons = order;
    ConfigHandler().setButtons(order);
}

void ButtonListView::reverseItemCheck(QListWidgetItem* item)
{
    if (m_dragMoved) {
        // The press ended a reorder drag, not a click on the check box. Save the
        // order here: this runs inside the base class' release handler, before
        // mouseReleaseEvent() gets control back.
        m_dragMoved = false;
        syncOrderFromView();
        return;
    }
    if (item == nullptr || item != m_pressItem) {
        return;
    }
    if (item->checkState() != m_pressState) {
        // The click landed on the check box indicator, which Qt toggles by
        // itself; toggling again here would cancel it out.
        return;
    }

    m_applyingOrder = true;
    item->setCheckState(m_pressState == Qt::Checked ? Qt::Unchecked
                                                    : Qt::Checked);
    m_applyingOrder = false;
    syncOrderFromView();
}

void ButtonListView::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        m_pressItem = itemAt(event->pos());
        m_pressPos = event->pos();
        m_pressState = m_pressItem ? m_pressItem->checkState() : Qt::Unchecked;
        m_dragMoved = false;
    }
    QListWidget::mousePressEvent(event);
}

void ButtonListView::mouseMoveEvent(QMouseEvent* event)
{
    updateHover(itemAt(event->pos()));

    const bool leftHeld = event->buttons() & Qt::LeftButton;
    if (!leftHeld || m_pressItem == nullptr) {
        QListWidget::mouseMoveEvent(event);
        return;
    }
    if (!m_dragging) {
        if ((event->pos() - m_pressPos).manhattanLength() < dragThreshold()) {
            QListWidget::mouseMoveEvent(event);
            return;
        }
        beginDrag(event->pos());
    }

    updateDrag(event->pos());
    event->accept();
}

void ButtonListView::mouseReleaseEvent(QMouseEvent* event)
{
    const bool wasDragging = m_dragging;
    if (wasDragging) {
        endDrag();
    }
    QListWidget::mouseReleaseEvent(event);
    // Rows are only ever ticked or dragged; a row left selected would keep the
    // system highlight colour (pink on this machine) and its focus rectangle.
    // Dropping the selection here covers the plain click as well, not just the
    // drag, and repaint() makes sure the tint is gone right away.
    clearSelection();
    setCurrentItem(nullptr);
    viewport()->repaint();
    if (m_dragMoved) {
        syncOrderFromView();
    }
    m_pressItem = nullptr;
    m_dragMoved = false;
}

// ---------------------------------------------------------------------------
// Live drag
//
// The row being dragged is grabbed into a pixmap; while the mouse moves that
// pixmap is painted on top of the list, and the slot the row came from is
// painted as an empty outline. Everything happens in paintEvent(), after the
// list has drawn itself: no second window, no item delegate.
// ---------------------------------------------------------------------------

void ButtonListView::beginDrag(const QPoint& pos)
{
    if (m_pressItem == nullptr) {
        return;
    }
    const QRect rect = visualItemRect(m_pressItem);
    if (!rect.isValid()) {
        m_pressItem = nullptr;
        return;
    }

    // The press selected this row, and a selected row is rendered on top of the
    // system highlight colour. Drop that state *before* grabbing, so the colour
    // never ends up inside the floating copy; grab() re-renders the row, it does
    // not copy pixels off the screen.
    clearSelection();
    setCurrentItem(nullptr);
    // The row under the cursor becomes the floating copy, so the tint has to
    // go before the drag overlay is painted.
    updateHover(nullptr);

    m_dragPixmap = viewport()->grab(rect);

    m_dragging = true;
    m_dragMoved = true;
    m_grabOffset = pos - rect.topLeft();
    m_dragTopLeft = rect.topLeft();
    viewport()->setCursor(Qt::ClosedHandCursor);
    viewport()->update();
}

void ButtonListView::paintEvent(QPaintEvent* event)
{
    QListWidget::paintEvent(event);
    if (m_dragging) {
        QPainter painter(viewport());
        paintDragOverlay(painter);
        return;
    }
    paintHover();
}

void ButtonListView::leaveEvent(QEvent* event)
{
    updateHover(nullptr);
    QListWidget::leaveEvent(event);
}

bool ButtonListView::viewportEvent(QEvent* event)
{
    // The viewport gets hover events (WA_Hover) rather than plain mouse moves,
    // so the row under the cursor is tracked here as well.
    switch (event->type()) {
        case QEvent::HoverEnter:
        case QEvent::HoverMove: {
            const auto* hover = static_cast<QHoverEvent*>(event);
            updateHover(itemAt(hover->position().toPoint()));
            break;
        }
        case QEvent::HoverLeave:
        case QEvent::Leave:
            updateHover(nullptr);
            break;
        default:
            break;
    }
    return QListWidget::viewportEvent(event);
}

void ButtonListView::updateHover(QListWidgetItem* item)
{
    if (item == m_hoverItem) {
        return;
    }
    const QRect oldRect =
      m_hoverItem != nullptr ? visualItemRect(m_hoverItem) : QRect();
    m_hoverItem = item;
    const QRect newRect = item != nullptr ? visualItemRect(item) : QRect();
    if (oldRect.isValid()) {
        viewport()->update(oldRect);
    }
    if (newRect.isValid()) {
        viewport()->update(newRect);
    }
}

void ButtonListView::paintHover()
{
    if (m_hoverItem == nullptr) {
        return;
    }
    const QRect rect = visualItemRect(m_hoverItem);
    if (!rect.isValid()) {
        return;
    }
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(m_hoverColor);
    painter.drawRoundedRect(QRectF(rect).adjusted(2, 1, -2, -2), 6, 6);
}

void ButtonListView::initViewItemOption(QStyleOptionViewItem* option) const
{
    QListWidget::initViewItemOption(option);
    // Selection and focus are internal state only: the row must never be
    // painted with the highlight colour or a focus rectangle around it.
    option->state &=
      ~(QStyle::State_Selected | QStyle::State_HasFocus);
}

void ButtonListView::paintDragOverlay(QPainter& painter)
{
    // 1. Blank out the slot the row came from, so it reads as an empty place.
    if (m_pressItem != nullptr) {
        const QRect slot = visualItemRect(m_pressItem);
        if (slot.isValid()) {
            // Use the colour the list actually paints its rows with, otherwise
            // the blank slot turns into a visible block of a different shade.
            const QColor background =
              viewport()->palette().color(viewport()->backgroundRole());
            painter.fillRect(slot, background);
            QPen pen(palette().color(QPalette::Mid));
            pen.setStyle(Qt::DashLine);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(slot).adjusted(3, 3, -3, -3), 3, 3);
        }
    }

    // 2. The floating copy, following the cursor.
    if (m_dragPixmap.isNull()) {
        return;
    }
    painter.drawPixmap(m_dragTopLeft, m_dragPixmap);
    const QSize logical = m_dragPixmap.deviceIndependentSize().toSize();
    painter.setPen(QPen(palette().color(QPalette::Mid), 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(QRect(m_dragTopLeft, logical).adjusted(0, 0, -1, -1));
}

void ButtonListView::relocateRow(const QPoint& pos)
{
    if (m_pressItem == nullptr) {
        return;
    }
    const int from = row(m_pressItem);
    if (from < 0) {
        return;
    }

    // Insertion point in the *current* row order, before the dragged row is
    // taken out: above the middle of a row means "before it", below means
    // "after it". That is what makes a neighbour only slide away once the
    // floating copy has covered half of it.
    int insertAt = -1;
    if (QListWidgetItem* over = itemAt(pos)) {
        const QRect rect = visualItemRect(over);
        insertAt = row(over) + (pos.y() > rect.center().y() ? 1 : 0);
    } else if (count() > 0) {
        insertAt = (pos.y() < visualItemRect(item(0)).top()) ? 0 : count();
    }
    if (insertAt < 0) {
        return;
    }
    if (insertAt > from) {
        --insertAt; // the row is removed before it is re-inserted
    }
    if (insertAt == from) {
        return;
    }

    m_applyingOrder = true;
    QListWidgetItem* moved = takeItem(from);
    insertItem(insertAt, moved);
    m_applyingOrder = false;
}

void ButtonListView::updateDrag(const QPoint& pos)
{
    if (m_dragPixmap.isNull()) {
        return;
    }
    viewport()->setCursor(Qt::ClosedHandCursor);
    m_dragTopLeft = pos - m_grabOffset;

    // Auto-scroll while the cursor sits near the top/bottom edge. Done before
    // the row calculation so the row under the cursor is the post-scroll one.
    QScrollBar* bar = verticalScrollBar();
    if (pos.y() < 18) {
        bar->setValue(bar->value() - 12);
    } else if (pos.y() > viewport()->height() - 18) {
        bar->setValue(bar->value() + 12);
    }

    relocateRow(pos);
    // Whole viewport: the previous position of the floating row has to be
    // cleaned up as well.
    viewport()->update();
}

void ButtonListView::endDrag()
{
    cancelDrag();
    syncOrderFromView();
}

void ButtonListView::cancelDrag()
{
    m_dragging = false;
    m_dragPixmap = QPixmap();
    viewport()->unsetCursor();
    // repaint(), not update(): the empty slot and the floating row are painted
    // straight onto the viewport, and an asynchronous update left them behind
    // on screen after the drop.
    viewport()->repaint();
}

void ButtonListView::selectAll()
{
    // "Select all" must not throw away the order the user dragged the rows into:
    // it only ticks everything. The resulting order is the current row order,
    // i.e. the configured order followed by the buttons that were still off.
    m_applyingOrder = true;
    for (int i = 0; i < this->count(); ++i) {
        QListWidgetItem* item = this->item(i);
        item->setCheckState(Qt::Checked);
    }
    m_applyingOrder = false;
    syncOrderFromView();
}

void ButtonListView::updateComponents()
{
    // Rebuilding the rows below invalidates the item pointers held by an
    // in-flight drag, so drop the drag first.
    if (m_dragging) {
        cancelDrag();
    }
    m_pressItem = nullptr;
    m_dragMoved = false;
    m_hoverItem = nullptr;

    // Deduplicated copy of the configured order.
    QList<CaptureTool::Type> configured;
    for (const CaptureTool::Type t : ConfigHandler().buttons()) {
        if (!configured.contains(t)) {
            configured << t;
        }
    }
    m_listButtons = configured;

    // Desired row order: the enabled buttons in their configured order first,
    // then the remaining ones in the built-in order.
    QList<int> desired;
    for (const CaptureTool::Type t : configured) {
        desired << static_cast<int>(t);
    }
    for (const CaptureTool::Type t :
         CaptureToolButton::getIterableButtonTypes()) {
        if (!configured.contains(t)) {
            desired << static_cast<int>(t);
        }
    }

    QList<int> currentChecked;
    for (int i = 0; i < count(); ++i) {
        if (item(i)->checkState() == Qt::Checked) {
            currentChecked << item(i)->data(Qt::UserRole).toInt();
        }
    }
    QList<int> desiredChecked;
    for (const CaptureTool::Type t : configured) {
        desiredChecked << static_cast<int>(t);
    }

    const QList<int> current = currentRowOrder();
    const bool sameRows =
      QSet<int>(current.begin(), current.end()) ==
      QSet<int>(desired.begin(), desired.end());

    // Rebuilding the rows is only needed when the stored order really changed
    // (or the row set differs). Rebuilding on every config change would make the
    // list jump around, and the config file is rewritten after every capture
    // (draw colour, thickness ...).
    if (!sameRows || currentChecked != desiredChecked) {
        m_applyingOrder = true;
        clear();
        for (const int t : desired) {
            const auto type = static_cast<CaptureTool::Type>(t);
            createRow(type, configured.contains(type));
        }
        m_applyingOrder = false;
        return;
    }

    // Same rows in the same order: only refresh the check marks.
    m_applyingOrder = true;
    for (int i = 0; i < count(); ++i) {
        auto* row = item(i);
        const auto t =
          static_cast<CaptureTool::Type>(row->data(Qt::UserRole).toInt());
        row->setCheckState(configured.contains(t) ? Qt::Checked
                                                  : Qt::Unchecked);
    }
    m_applyingOrder = false;
}
