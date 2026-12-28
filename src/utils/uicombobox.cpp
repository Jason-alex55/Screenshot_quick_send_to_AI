// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "uicombobox.h"
#include "uitheme.h"

#include <QEvent>
#include <QListView>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QStyledItemDelegate>

namespace {
constexpr int kPadding = 12;
constexpr int kArrow = 26;

class ChoiceDelegate final : public QStyledItemDelegate
{
public:
    explicit ChoiceDelegate(QComboBox* box)
      : QStyledItemDelegate(box)
      , m_box(box)
    {}

    QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex& index) const override
    {
        return { opt.fontMetrics.horizontalAdvance(index.data().toString()) + 54,
                 qMax(36, opt.fontMetrics.height() + 15) };
    }

    void paint(QPainter* p, const QStyleOptionViewItem& opt,
               const QModelIndex& index) const override
    {
        const auto& theme = UiTheme::instance();
        const bool enabled = opt.state & QStyle::State_Enabled;
        const bool checked = index.row() == m_box->currentIndex();
        const bool active = enabled && (opt.state & (QStyle::State_Selected |
                                                     QStyle::State_MouseOver));
        const auto tile = opt.rect.adjusted(1, 1, -1, -1);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (active || checked) {
            p->setPen(Qt::NoPen);
            p->setBrush(checked ? UiTheme::blend(theme.panel, theme.accent,
                                                theme.dark ? .25 : .12) : theme.hover);
            p->drawRoundedRect(tile, 11, 11);
        }

        const auto label = QStyle::visualRect(opt.direction, tile,
                                               tile.adjusted(12, 0, -34, 0));
        p->setPen(enabled ? theme.text : theme.muted);
        p->setFont(opt.font);
        p->drawText(label, Qt::AlignVCenter | Qt::AlignLeading | Qt::TextSingleLine,
                    opt.fontMetrics.elidedText(index.data().toString(),
                                               Qt::ElideRight, label.width()));
        if (checked) {
            const int x = opt.direction == Qt::RightToLeft ? tile.left() + 18
                                                          : tile.right() - 18;
            p->translate(x, tile.center().y());
            p->setPen(QPen(enabled ? theme.accent : theme.muted, 2.1, Qt::SolidLine,
                           Qt::RoundCap, Qt::RoundJoin));
            p->drawPolyline(QPolygonF{ { -5, 0 }, { -1.5, 3.5 }, { 5.5, -4 } });
        }
        p->restore();
    }

private:
    QComboBox* m_box;
};
}

UiComboBox::UiComboBox(QWidget* parent)
  : QComboBox(parent)
{
    setCursor(Qt::PointingHandCursor);
    setMaxVisibleItems(9);
    setAttribute(Qt::WA_Hover);
    auto* list = new QListView;
    list->setUniformItemSizes(true);
    list->setMouseTracking(true);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list->setTextElideMode(Qt::ElideRight);
    list->setCursor(Qt::PointingHandCursor);
    list->viewport()->setAttribute(Qt::WA_Hover);
    setView(list);
    // Installing a view can reset the policies. Keep a scroll thumb on long lists.
    list->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setItemDelegate(new ChoiceDelegate(this));
    auto* popup = list->window();
    if (popup->windowType() == Qt::Popup) {
        popup->installEventFilter(this);
        popup->setObjectName("choicePopup");
    }
    connect(&m_open, &QVariantAnimation::valueChanged, this, [this] { update(); });
    connect(&UiTheme::instance(), &UiTheme::changed, this, &UiComboBox::updatePopup);
    updatePopup();
}

void UiComboBox::updatePopup()
{
    const auto& t = UiTheme::instance();
    setStyleSheet(QStringLiteral(
      "QComboBox{combobox-popup:0;border:none;background:transparent;font-size:10.5pt;}"
      "QFrame#choicePopup{background:%1;border:1px solid %2;border-radius:18px;}"
      "QListView{background:%1;border:1px solid %2;padding:5px;border-radius:17px;"
      "outline:none;font-size:10.5pt;}"
      "QScrollBar:vertical{width:8px;margin:3px 0;background:transparent;}"
      "QScrollBar::handle:vertical{min-height:24px;margin:0 1px;background:%3;border-radius:3px;}"
      "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}"
      "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:transparent;}")
                    .arg(t.panel.name(), t.border.name(),
                         UiTheme::blend(t.panel, t.text, .32).name()));
    update();
}

QSize UiComboBox::sizeHint() const
{
    QSize hint = QComboBox::sizeHint();
    hint.setHeight(qMax(32, fontMetrics().height() + 13));
    hint.setWidth(qMax(90, hint.width() + kPadding + 5));
    return hint;
}

QSize UiComboBox::minimumSizeHint() const
{
    return { 86, sizeHint().height() };
}

void UiComboBox::showPopup()
{
    auto* popup = view()->window();
    if (popup->windowType() == Qt::Popup) {
        const int desired = qMax(172, view()->sizeHintForColumn(0) + 26);
        const int available = screen()->availableGeometry().width() - 16;
        popup->setMinimumWidth(qMin(available, qMax(width(), desired)));
    }
    QComboBox::showPopup();
}

bool UiComboBox::eventFilter(QObject* watched, QEvent* event)
{
    auto* popup = qobject_cast<QWidget*>(watched);
    if (popup && popup->windowType() == Qt::Popup) {
        if (event->type() == QEvent::Show || event->type() == QEvent::Resize) {
            QPainterPath clip;
            clip.addRoundedRect(QRectF(popup->rect()), 18, 18);
            popup->setMask(QRegion(clip.toFillPolygon().toPolygon()));
        }
        if (event->type() == QEvent::Show || event->type() == QEvent::Hide) {
            m_expanded = event->type() == QEvent::Show;
            UiTheme::transition(m_open, m_open.currentValue().toReal(),
                                m_expanded ? 1. : 0., 170);
            update();
        }
    }
    return QComboBox::eventFilter(watched, event);
}

void UiComboBox::paintEvent(QPaintEvent*)
{
    const auto& t = UiTheme::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF pill = QRectF(rect()).adjusted(1, 1, -1, -1);
    const bool focus = isEnabled() && (hasFocus() || m_expanded);
    const bool hover = isEnabled() && underMouse();
    const QColor base = UiTheme::blend(t.hover, t.accent,
                                       focus ? .095 : hover ? .065 : 0.);
    p.setBrush(base);
    p.setPen(focus ? QPen(t.accent, 1.5) : QPen(t.border, 1));
    p.drawRoundedRect(pill, pill.height() / 2, pill.height() / 2);
    const bool empty = currentIndex() < 0;
    const auto textRect = QStyle::visualRect(layoutDirection(), rect(),
                                               rect().adjusted(kPadding, 0, -kArrow, 0));
    p.setPen(isEnabled() && !empty ? t.text : t.muted);
    p.drawText(textRect, Qt::AlignLeading | Qt::AlignVCenter | Qt::TextSingleLine,
               fontMetrics().elidedText(empty ? placeholderText() : currentText(),
                                        Qt::ElideRight, textRect.width()));
    p.translate(isRightToLeft() ? 16 : width() - 16, height() / 2.);
    p.rotate(180 * m_open.currentValue().toReal());
    p.setPen(QPen(focus ? t.accent : t.muted, 1.8, Qt::SolidLine,
                   Qt::RoundCap, Qt::RoundJoin));
    p.drawPolyline(QPolygonF{ { -4, -1.5 }, { 0, 2.5 }, { 4, -1.5 } });
}
