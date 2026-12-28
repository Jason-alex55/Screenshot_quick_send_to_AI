// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ocrtextpanel.h"
#include "utils/uitheme.h"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace translate {

OcrTextPanel::OcrTextPanel(QWidget* parent)
  : QWidget(parent)
{
    setObjectName(QStringLiteral("ocrTextPanel"));
    setAttribute(Qt::WA_StyledBackground, true);
    setAttribute(Qt::WA_NoMousePropagation, true);
    setFocusPolicy(Qt::ClickFocus);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(12, 10, 12, 10);
    root->setSpacing(8);

    auto* header = new QHBoxLayout();
    header->setSpacing(6);
    m_title = new QLabel(tr("文字识别"), this);
    m_title->setObjectName(QStringLiteral("ocrPanelTitle"));
    m_closeButton = new QToolButton(this);
    m_closeButton->setObjectName(QStringLiteral("ocrPanelClose"));
    m_closeButton->setText(QStringLiteral("\u00d7"));
    m_closeButton->setToolTip(tr("关闭文字识别面板"));
    m_closeButton->setFixedSize(24, 24);
    m_closeButton->setAutoRaise(true);
    m_closeButton->setCursor(Qt::PointingHandCursor);
    header->addWidget(m_title);
    header->addStretch(1);
    header->addWidget(m_closeButton);
    root->addLayout(header);

    m_editor = new QPlainTextEdit(this);
    m_editor->setObjectName(QStringLiteral("ocrPanelText"));
    m_editor->setReadOnly(true);
    m_editor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    m_editor->setFocusPolicy(Qt::StrongFocus);
    root->addWidget(m_editor, 1);

    auto* footer = new QHBoxLayout();
    footer->addStretch(1);
    m_copyButton = new QPushButton(tr("复制全部"), this);
    m_copyButton->setObjectName(QStringLiteral("ocrPanelCopy"));
    m_copyButton->setCursor(Qt::PointingHandCursor);
    m_copyButton->setEnabled(false);
    footer->addWidget(m_copyButton);
    root->addLayout(footer);

    UiTheme::instance().bindStyle(this, QStringLiteral(
      "#ocrTextPanel { background: palette(base); border: 1px solid palette(mid);"
      " border-radius: 18px; }"
      "#ocrPanelTitle { color: palette(text); font-size: 14px; font-weight: 600;"
      " background: transparent; }"
      "#ocrPanelText { background: palette(window); color: palette(text);"
      " border: none; border-radius: 11px; padding: 9px; font-size: 14px;"
      " selection-background-color: palette(highlight);"
      " selection-color: palette(highlighted-text); }"
      "#ocrPanelClose { color: palette(dark); border: none; background: transparent;"
      " font-size: 17px; border-radius: 12px; }"
      "#ocrPanelClose:hover { color: palette(text); background: palette(alternate-base); }"
      "#ocrPanelCopy { background: palette(highlight); color: palette(highlighted-text);"
      " border: none; border-radius: 15px; padding: 6px 16px; min-height: 18px; }"
      "#ocrPanelCopy:hover { background: %MAIN%; color: %ON_MAIN%; }"
      "#ocrPanelCopy:disabled { background: palette(alternate-base); color: palette(dark); }"));
    resize(360, 300);
    hide();

    connect(m_closeButton, &QToolButton::clicked, this, [this]() {
        hide();
        emit closeRequested();
    });
    connect(m_copyButton, &QPushButton::clicked, this, &OcrTextPanel::copyAll);
}

QString OcrTextPanel::text() const
{
    return m_editor != nullptr ? m_editor->toPlainText() : QString();
}

void OcrTextPanel::showText(const QString& text, int lineCount, const QRect& selection)
{
    m_title->setText(tr("文字识别 · %1 行").arg(lineCount));
    m_editor->setPlainText(text);
    m_editor->setPlaceholderText({});
    m_copyButton->setText(tr("复制全部"));
    m_copyButton->setEnabled(!text.isEmpty());
    relocate(selection);
    show();
    raise();
    m_editor->setFocus(Qt::OtherFocusReason);
}

void OcrTextPanel::showEmpty(const QRect& selection)
{
    showMessage(tr("没有识别到文字"), selection);
}

void OcrTextPanel::showError(const QString& error, const QRect& selection)
{
    showMessage(tr("识别失败\n%1").arg(error), selection);
}

void OcrTextPanel::showMessage(const QString& message, const QRect& selection)
{
    m_title->setText(tr("文字识别"));
    m_editor->clear();
    m_editor->setPlaceholderText(message);
    m_copyButton->setText(tr("复制全部"));
    m_copyButton->setEnabled(false);
    relocate(selection);
    show();
    raise();
}

void OcrTextPanel::copyAll()
{
    const QString content = text();
    if (content.isEmpty()) {
        return;
    }
    if (QClipboard* clipboard = QApplication::clipboard()) {
        clipboard->setText(content);
    }
    m_copyButton->setText(tr("已复制"));
    emit textCopied(content);
    QTimer::singleShot(1600, this, [this]() {
        m_copyButton->setText(tr("复制全部"));
    });
}

void OcrTextPanel::relocate(const QRect& selection)
{
    QWidget* host = parentWidget();
    if (host == nullptr) {
        return;
    }
    const int margin = 12;
    const int gap = 12;
    int panelW = 360;
    if (panelW > host->width() - 2 * margin) {
        panelW = qMax(220, host->width() - 2 * margin);
    }
    int panelH = qBound(200, selection.height(), 440);
    if (panelH > host->height() - 2 * margin) {
        panelH = qMax(160, host->height() - 2 * margin);
    }
    if (width() != panelW || height() != panelH) {
        setFixedSize(panelW, panelH);
    }
    int x = selection.right() + 1 + gap;
    if (x + panelW > host->width() - margin) {
        const int leftX = selection.left() - gap - panelW;
        x = leftX >= margin ? leftX : host->width() - panelW - margin;
    }
    x = qBound(margin, x, qMax(margin, host->width() - panelW - margin));
    const int maxY = qMax(margin, host->height() - panelH - margin);
    const int y = qBound(margin, selection.top(), maxY);
    move(x, y);
}

} // namespace translate
