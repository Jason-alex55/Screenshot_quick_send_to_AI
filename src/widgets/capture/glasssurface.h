// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors


#pragma once

#include <QFrame>
#include <QPixmap>
#include <QVariantAnimation>

class GlassSurface : public QFrame
{
public:
    enum class Role { Neutral, Toolbar };
    explicit GlassSurface(QWidget* parent, Role role = Role::Neutral);
    void setBackdrop(const QPixmap& image);
    void setEmphasis(bool active);

protected:
    void showEvent(QShowEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void sampleBackdrop();
    QPixmap m_backdrop, m_frost;
    QRect m_sample;
    const Role m_role;
    QVariantAnimation m_arrival, m_focus;
};
