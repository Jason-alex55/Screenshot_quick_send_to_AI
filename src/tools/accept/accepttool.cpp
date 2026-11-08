// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "accepttool.h"

#include <QApplication>
#include <QPainter>
#include <QStyle>
#if defined(Q_OS_MACOS)
#include "widgets/capture/capturewidget.h"
#include <QWidget>
#endif

AcceptTool::AcceptTool(QObject* parent)
  : AbstractActionTool(parent)
{}

bool AcceptTool::closeOnButtonPressed() const
{
    return true;
}

QIcon AcceptTool::icon(const QColor& background, bool inEditor) const
{
    Q_UNUSED(inEditor)
    return QIcon(iconPath(background) + "accept.svg");
}

QString AcceptTool::name() const
{
    return tr("Accept");
}

CaptureTool::Type AcceptTool::type() const
{
    return CaptureTool::TYPE_ACCEPT;
}

QString AcceptTool::description() const
{
    return tr("Accept the capture");
}

CaptureTool* AcceptTool::copy(QObject* parent)
{
    return new AcceptTool(parent);
}

void AcceptTool::pressed(CaptureContext& context)
{
    // AIShot: in a normal GUI capture no export task is set, so finishing used
    // to do literally nothing (Flameshot::exportCapture only handles the tasks
    // it is given). The user-visible contract for the ✓ button is "I'm done,
    // give me the shot" - put it on the clipboard, exactly like the Copy
    // button does, without baking the selection UI into the image.
    if (context.request.tasks() == CaptureRequest::NO_TASK) {
        emit requestAction(REQ_CLEAR_SELECTION);
        context.request.addTask(CaptureRequest::COPY);
    }

    emit requestAction(REQ_CAPTURE_DONE_OK);
    if (context.request.tasks() & CaptureRequest::PIN) {
        QRect geometry = context.selection;
        geometry.moveTopLeft(geometry.topLeft() + context.widgetOffset);
        context.request.addTask(CaptureRequest::PIN);
    }
    emit requestAction(REQ_CLOSE_GUI);
}
