// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "scrolltool.h"

namespace scroll {

void ensureToolbarEntry(QVector<CaptureTool::Type>* buttons)
{
    if (buttons == nullptr ||
        buttons->contains(CaptureTool::TYPE_SCROLL)) {
        return;
    }
    const int rope = buttons->indexOf(CaptureTool::TYPE_HANGROPE);
    if (rope >= 0) {
        buttons->insert(rope + 1, CaptureTool::TYPE_SCROLL);
        return;
    }
    const int accept = buttons->indexOf(CaptureTool::TYPE_ACCEPT);
    if (accept >= 0) {
        buttons->insert(accept, CaptureTool::TYPE_SCROLL);
    } else {
        buttons->append(CaptureTool::TYPE_SCROLL);
    }
}

} // namespace scroll

ScrollTool::ScrollTool(QObject* parent)
  : AbstractActionTool(parent)
{}

bool ScrollTool::closeOnButtonPressed() const
{
    return true;
}

QIcon ScrollTool::icon(const QColor& background, bool inEditor) const
{
    Q_UNUSED(inEditor)
    return QIcon(iconPath(background) + "scroll-down.svg");
}

QString ScrollTool::name() const
{
    return tr("滚动长截图");
}

CaptureTool::Type ScrollTool::type() const
{
    return CaptureTool::TYPE_SCROLL;
}

QString ScrollTool::description() const
{
    return tr("固定这块选区，往上往下滚都能自动拼成一张长图");
}

CaptureTool* ScrollTool::copy(QObject* parent)
{
    return new ScrollTool(parent);
}

void ScrollTool::pressed(CaptureContext& context)
{
    Q_UNUSED(context)
    // The widget owns the hand-over: it is the only place that knows the global
    // rect of the selection and the clean crop behind it.
    emit requestAction(REQ_SCROLL_CAPTURE);
}
