// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "aisearchtool.h"

#include <QPainter>

AISearchTool::AISearchTool(QObject* parent)
  : AbstractActionTool(parent)
{}

bool AISearchTool::closeOnButtonPressed() const
{
    return false;
}

QIcon AISearchTool::icon(const QColor& background, bool inEditor) const
{
    Q_UNUSED(inEditor)
    return QIcon(iconPath(background) + "auto-awesome.svg");
}

QString AISearchTool::name() const
{
    return tr("AI Search");
}

CaptureTool::Type AISearchTool::type() const
{
    return CaptureTool::TYPE_AISEARCH;
}

QString AISearchTool::description() const
{
    return tr("Analyze the screenshot with AI");
}

CaptureTool* AISearchTool::copy(QObject* parent)
{
    return new AISearchTool(parent);
}

void AISearchTool::pressed(CaptureContext& context)
{
    Q_UNUSED(context)
    emit requestAction(REQ_AI_SEARCH);
}
