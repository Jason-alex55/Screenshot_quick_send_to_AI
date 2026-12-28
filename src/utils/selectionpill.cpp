// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors


#include "selectionpill.h"
#include "uitheme.h"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QEvent>
#include <QPainter>
#include <QTabBar>

SelectionPill::SelectionPill(QWidget* parent, Role role)
  : QWidget(parent)
  , m_role(role)
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    hide();
    connect(&UiTheme::instance(), &UiTheme::changed, this, [this] { update(); });
    connect(&m_motion, &QVariantAnimation::valueChanged, this, [this](QVariant v) {
        const auto progress = v.toReal();
        const auto delta = m_end.center() - m_start.center();
        const auto center = m_start.center() + delta * progress;
        QRect box(QPoint(), m_start.size() + (m_end.size() - m_start.size()) * progress);
        box.moveCenter(center);
        setGeometry(box);
    });
}

void SelectionPill::track(QButtonGroup* group)
{
    const auto select = [this](QAbstractButton* button, bool checked) {
        if (checked && button) {
            if (m_target) {
                m_target->removeEventFilter(this);
            }
            m_target = button;
            button->installEventFilter(this);
            align(true);
        }
    };
    connect(group, &QButtonGroup::buttonToggled, this, select);
    select(group->checkedButton(), true);
}

void SelectionPill::track(QTabBar* tabs)
{
    m_target = tabs;
    tabs->installEventFilter(this);
    connect(tabs, &QTabBar::currentChanged, this, [this] { align(true); });
    connect(tabs, &QTabBar::tabMoved, this, [this] { align(false); });
    align(false);
}

bool SelectionPill::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_target) {
        switch (event->type()) {
            case QEvent::Show:
            case QEvent::Move:
            case QEvent::Resize:
            case QEvent::LayoutRequest:
                align(false);
                break;
            case QEvent::Paint:
                // The tab strip may scroll without changing the bar geometry.
                if (m_role == Role::Tab) {
                    align(false);
                }
                break;
            default:
                break;
        }
    }
    return false;
}

void SelectionPill::align(bool animate)
{
    if (!m_target) {
        return;
    }
    QRect dest = m_target->geometry();
    if (auto* tabs = qobject_cast<QTabBar*>(m_target.data())) {
        if (tabs->currentIndex() < 0) {
            m_motion.stop();
            m_end = {};
            hide();
            return;
        }
        dest = tabs->tabRect(tabs->currentIndex()).adjusted(0, 0, -3, -4)
                 .intersected(tabs->rect()).translated(tabs->pos());
    }
    if (dest == m_end) {
        return;
    }
    m_start = geometry();
    m_end = dest;
    m_motion.stop();
    if (dest.isEmpty()) {
        hide();
        return;
    }
    if (animate && isVisible() && UiTheme::animationsEnabled()) {
        UiTheme::transition(m_motion, 0, 1, 225, true);
    } else {
        setGeometry(dest);
        lower();
        show();
    }
}

void SelectionPill::paintEvent(QPaintEvent*)
{
    const auto& t = UiTheme::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const bool segment = m_role == Role::Segment;
    const QColor base = segment ?
      (t.dark ? QColor("#636366") : t.panel) :
      UiTheme::blend(t.panel, t.main, t.dark ? .29 : .15);
    const QRectF lens = QRectF(rect()).adjusted(1, 1, -1, -1);
    const auto radius = lens.height() / 2;
    QLinearGradient light(lens.topLeft(), lens.bottomLeft());
    light.setColorAt(0, UiTheme::blend(base, Qt::white, t.dark ? .08 : .19));
    light.setColorAt(1, base);
    p.setPen(QColor(0, 0, 0, 20));
    p.setBrush(light);
    p.drawRoundedRect(lens.translated(0, .7), radius, radius);
    p.setPen(QColor(255, 255, 255, t.dark ? 34 : 155));
    p.drawRoundedRect(lens, radius, radius);
}
