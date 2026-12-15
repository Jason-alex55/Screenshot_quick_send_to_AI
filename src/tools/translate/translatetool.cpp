// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "translatetool.h"

namespace translate {

void ensureTranslationToolbarEntry(QVector<CaptureTool::Type>* buttons)
{
    if (buttons == nullptr || buttons->contains(CaptureTool::TYPE_TRANSLATE)) {
        return;
    }
    const int scroll = buttons->indexOf(CaptureTool::TYPE_SCROLL);
    if (scroll >= 0) {
        buttons->insert(scroll + 1, CaptureTool::TYPE_TRANSLATE);
        return;
    }
    const int rope = buttons->indexOf(CaptureTool::TYPE_HANGROPE);
    if (rope >= 0) {
        buttons->insert(rope + 1, CaptureTool::TYPE_TRANSLATE);
        return;
    }
    const int accept = buttons->indexOf(CaptureTool::TYPE_ACCEPT);
    if (accept >= 0) {
        buttons->insert(accept, CaptureTool::TYPE_TRANSLATE);
    } else {
        buttons->append(CaptureTool::TYPE_TRANSLATE);
    }
}

} // namespace translate

TranslateTool::TranslateTool(QObject* parent)
  : AbstractActionTool(parent)
{}

bool TranslateTool::closeOnButtonPressed() const
{
    // Stay on screen, like AI search: the window opens next to the selection.
    return false;
}

QIcon TranslateTool::icon(const QColor& background, bool inEditor) const
{
    Q_UNUSED(inEditor)
    return QIcon(iconPath(background) + "translate.svg");
}

QString TranslateTool::name() const
{
    return tr("翻译");
}

CaptureTool::Type TranslateTool::type() const
{
    return CaptureTool::TYPE_TRANSLATE;
}

QString TranslateTool::description() const
{
    return tr("识别选区里的文字并在原位显示译文（本地 OCR 与翻译，不联网）");
}

CaptureTool* TranslateTool::copy(QObject* parent)
{
    return new TranslateTool(parent);
}

void TranslateTool::pressed(CaptureContext& context)
{
    Q_UNUSED(context)
    emit requestAction(REQ_TRANSLATE);
}
