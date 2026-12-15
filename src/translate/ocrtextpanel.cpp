// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ocrtextpanel.h"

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

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("ocrPanelStatus"));
    m_status->setWordWrap(true);
    root->addWidget(m_status);

    m_editor = new QPlainTextEdit(this);
    m_editor->setObjectName(QStringLiteral("ocrPanelText"));
    m_editor->setReadOnly(true);
    m_editor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    m_editor->setFocusPolicy(Qt::StrongFocus);
    m_editor->setPlaceholderText(tr("正在识别文字…"));
    root->addWidget(m_editor, 1);

    auto* footer = new QHBoxLayout();
    footer->addStretch(1);
    m_copyButton = new QPushButton(tr("复制全部"), this);
    m_copyButton->setObjectName(QStringLiteral("ocrPanelCopy"));
    m_copyButton->setCursor(Qt::PointingHandCursor);
    m_copyButton->setEnabled(false);
    footer->addWidget(m_copyButton);
    root->addLayout(footer);

    setStyleSheet(QStringLiteral(
      "QWidget#ocrTextPanel { background-color: rgba(22, 22, 26, 246); "
      "border: 1px solid rgba(255, 255, 255, 40); border-radius: 10px; }"
      "QLabel#ocrPanelTitle { color: #f2f2f6; font-size: 13px; font-weight: 600; "
      "background: transparent; }"
      "QLabel#ocrPanelStatus { color: #b6b6c0; font-size: 12px; background: transparent; }"
      "QPlainTextEdit#ocrPanelText { background-color: rgba(255, 255, 255, 16); "
      "color: #ececf0; border: 1px solid rgba(255, 255, 255, 30); border-radius: 6px; "
      "padding: 6px; font-size: 13px; selection-background-color: rgba(84, 159, 255, 150); "
      "selection-color: #ffffff; }"
      "QToolButton#ocrPanelClose { color: #c8c8d2; border: none; background: transparent; "
      "font-size: 16px; }"
      "QToolButton#ocrPanelClose:hover { color: #ffffff; background: rgba(255, 255, 255, 28); "
      "border-radius: 4px; }"
      "QPushButton#ocrPanelCopy { background-color: rgba(84, 159, 255, 235); color: #ffffff; "
      "border: none; border-radius: 5px; padding: 5px 16px; font-size: 12px; }"
      "QPushButton#ocrPanelCopy:hover { background-color: rgba(105, 175, 255, 255); }"
      "QPushButton#ocrPanelCopy:disabled { background-color: rgba(255, 255, 255, 24); "
      "color: rgba(255, 255, 255, 96); }"));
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

QString OcrTextPanel::statusText() const
{
    return m_status != nullptr ? m_status->text() : QString();
}

void OcrTextPanel::setStatus(const QString& text, const QString& color)
{
    if (m_status == nullptr) {
        return;
    }
    m_status->setText(text);
    m_status->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(color));
}

void OcrTextPanel::resetCopyButton()
{
    if (m_copyButton != nullptr) {
        m_copyButton->setText(tr("复制全部"));
    }
}

void OcrTextPanel::showBusy(const QRect& selection, const QString& message)
{
    m_busy = true;
    m_baseStatus.clear();
    resetCopyButton();
    m_editor->clear();
    m_editor->setPlaceholderText(tr("正在识别文字…"));
    m_copyButton->setEnabled(false);
    setStatus(message.isEmpty()
                ? tr("正在识别文字…（首次使用会自动加载 OCR 模型）")
                : message,
              QStringLiteral("#8ac4ff"));
    relocate(selection);
    show();
    raise();
}

void OcrTextPanel::showText(const QString& text,
                            int lineCount,
                            qint64 ocrMs,
                            const QRect& selection)
{
    m_busy = false;
    resetCopyButton();
    m_editor->setPlainText(text);
    m_editor->setPlaceholderText(QString());
    m_copyButton->setEnabled(!text.isEmpty());
    m_baseStatus = tr("识别到 %1 行文字 · OCR %2 ms").arg(lineCount).arg(ocrMs);
    setStatus(m_baseStatus, QStringLiteral("#9ee6a4"));
    relocate(selection);
    show();
    raise();
    m_editor->setFocus(Qt::OtherFocusReason);
}

void OcrTextPanel::showEmpty(const QRect& selection, qint64 ocrMs)
{
    m_busy = false;
    m_baseStatus.clear();
    resetCopyButton();
    m_editor->clear();
    m_editor->setPlaceholderText(tr("没有识别到文字"));
    m_copyButton->setEnabled(false);
    setStatus(tr("没有识别到文字 · OCR %1 ms").arg(ocrMs), QStringLiteral("#c8c8d2"));
    relocate(selection);
    show();
    raise();
}

void OcrTextPanel::showError(const QString& error, const QRect& selection)
{
    m_busy = false;
    m_baseStatus.clear();
    resetCopyButton();
    m_editor->clear();
    m_editor->setPlaceholderText(tr("识别失败"));
    m_copyButton->setEnabled(false);
    setStatus(tr("识别失败：%1").arg(error), QStringLiteral("#ff8e8e"));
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
    setStatus(tr("已复制全部文字（%1 行）").arg(content.count(QLatin1Char('\n')) + 1),
              QStringLiteral("#9ee6a4"));
    emit textCopied(content);
    QTimer::singleShot(1600, this, [this]() {
        resetCopyButton();
        if (!m_baseStatus.isEmpty()) {
            setStatus(m_baseStatus, QStringLiteral("#9ee6a4"));
        }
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
