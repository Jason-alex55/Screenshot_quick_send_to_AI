// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "hangropetool.h"

HangRopeTool::HangRopeTool(QObject* parent)
  : AbstractActionTool(parent)
{}

bool HangRopeTool::closeOnButtonPressed() const
{
    return false;
}

QIcon HangRopeTool::icon(const QColor& background, bool inEditor) const
{
    Q_UNUSED(inEditor)
    return QIcon(iconPath(background) + "move_up.svg");
}

QString HangRopeTool::name() const
{
    return tr("挂到图绳");
}

CaptureTool::Type HangRopeTool::type() const
{
    return CaptureTool::TYPE_HANGROPE;
}

QString HangRopeTool::description() const
{
    return tr("把这张截图缩小挂到屏幕顶部的图绳上");
}

CaptureTool* HangRopeTool::copy(QObject* parent)
{
    return new HangRopeTool(parent);
}

void HangRopeTool::pressed(CaptureContext& context)
{
    Q_UNUSED(context)
    // The widget decides whether the rope is actually switched on; if it is
    // not, it keeps the overlay open and explains why.
    emit requestAction(REQ_HANG_ON_ROPE);
}
