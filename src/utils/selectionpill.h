// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors


#pragma once

#include <QPointer>
#include <QVariantAnimation>
#include <QWidget>

class QButtonGroup;
class QTabBar;

// A background for existing controls. Never participates in input or layout.
class SelectionPill final : public QWidget
{
public:
    enum class Role { Navigation, Segment, Tab };
    SelectionPill(QWidget* parent, Role role);
    void track(QButtonGroup* group);
    void track(QTabBar* tabs);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent*) override;

private:
    void align(bool animate);
    Role m_role;
    QPointer<QWidget> m_target;
    QVariantAnimation m_motion;
    QRect m_start;
    QRect m_end;
};
