// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ocrtool.h"

namespace ocr {

void ensureOcrToolbarEntry(QVector<CaptureTool::Type>* buttons)
{
    if (buttons == nullptr || buttons->contains(CaptureTool::TYPE_TEXT_OCR)) {
        return;
    }
    const int translateAt = buttons->indexOf(CaptureTool::TYPE_TRANSLATE);
    if (translateAt >= 0) {
        buttons->insert(translateAt + 1, CaptureTool::TYPE_TEXT_OCR);
        return;
    }
    const int scroll = buttons->indexOf(CaptureTool::TYPE_SCROLL);
    if (scroll >= 0) {
        buttons->insert(scroll + 1, CaptureTool::TYPE_TEXT_OCR);
        return;
    }
    const int rope = buttons->indexOf(CaptureTool::TYPE_HANGROPE);
    if (rope >= 0) {
        buttons->insert(rope + 1, CaptureTool::TYPE_TEXT_OCR);
        return;
    }
    const int accept = buttons->indexOf(CaptureTool::TYPE_ACCEPT);
    if (accept >= 0) {
        buttons->insert(accept, CaptureTool::TYPE_TEXT_OCR);
    } else {
        buttons->append(CaptureTool::TYPE_TEXT_OCR);
    }
}

} // namespace ocr

OcrTool::OcrTool(QObject* parent)
  : AbstractActionTool(parent)
{}

bool OcrTool::closeOnButtonPressed() const
{
    // Keep the overlay open: the recognised text appears beside the selection.
    return false;
}

QIcon OcrTool::icon(const QColor& background, bool inEditor) const
{
    Q_UNUSED(inEditor)
    return QIcon(iconPath(background) + "ocr.svg");
}

QString OcrTool::name() const
{
    return tr("文字识别");
}

CaptureTool::Type OcrTool::type() const
{
    return CaptureTool::TYPE_TEXT_OCR;
}

QString OcrTool::description() const
{
    return tr("识别选区里的文字，并在右侧显示可复制的文本（本地 OCR，不联网）");
}

CaptureTool* OcrTool::copy(QObject* parent)
{
    return new OcrTool(parent);
}

void OcrTool::pressed(CaptureContext& context)
{
    Q_UNUSED(context)
    emit requestAction(REQ_TEXT_OCR);
}
