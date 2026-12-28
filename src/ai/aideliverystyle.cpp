// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "aideliverybar.h"
#include "utils/uitheme.h"
#include <QGraphicsOpacityEffect>
#include <QLabel>

// Keep theme/configuration access out of the delivery state machine.
void AiDeliveryBar::applyTheme()
{
    UiTheme::instance().bindStyle(this, QStringLiteral(
      "#aiDelivery{border-radius:15px;background:%TINT%;}"
      "#aiDeliveryStatus{color:palette(text);background:transparent;}"
      "#aiDelivery QToolButton{color:palette(text);border:1px solid transparent;"
      "border-radius:12px;padding:4px 7px;}"
      "#aiDelivery QToolButton:hover{background:palette(base);border-color:palette(mid);}"
      "#aiDelivery QToolButton:focus{border-color:palette(highlight);}"
      "#aiDelivery #aiRetry{background:palette(highlight);color:palette(highlighted-text);}"));

    // Animate only the label. The native browser keeps its bounds and focus.
    auto* opacity = new QGraphicsOpacityEffect(m_status);
    opacity->setOpacity(1);
    m_status->setGraphicsEffect(opacity);
    connect(&m_reveal, &QVariantAnimation::valueChanged, opacity,
            [opacity](QVariant v) { opacity->setOpacity(v.toReal()); });
    connect(this, &AiDeliveryBar::statusChanged, this, [this] {
        UiTheme::transition(m_reveal, .55, 1, 150);
    });
}
