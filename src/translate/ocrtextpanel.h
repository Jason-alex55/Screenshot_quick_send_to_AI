// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QRect>
#include <QString>
#include <QWidget>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QToolButton;

namespace translate {

// Panel shown beside the selection after pressing the OCR button: the
// recognised text in a read-only text box (selectable / copyable) plus a
// one-click "复制全部" button. It is a child of the capture overlay, not a
// separate top-level window, so the screenshot stays visible and usable.
class OcrTextPanel : public QWidget
{
    Q_OBJECT
public:
    explicit OcrTextPanel(QWidget* parent = nullptr);

    void showBusy(const QRect& selection, const QString& message = QString());
    void showText(const QString& text, int lineCount, qint64 ocrMs, const QRect& selection);
    void showEmpty(const QRect& selection, qint64 ocrMs);
    void showError(const QString& error, const QRect& selection);
    // Moves the panel beside `selection` (parent coordinates), preferring the
    // right side, then the left side, finally the right edge of the overlay.
    void relocate(const QRect& selection);

    bool isBusy() const { return m_busy; }
    QString text() const;
    QString statusText() const;

private:
    void copyAll();
    void setStatus(const QString& text, const QString& color);
    void resetCopyButton();

    QLabel* m_title{ nullptr };
    QLabel* m_status{ nullptr };
    QPlainTextEdit* m_editor{ nullptr };
    QPushButton* m_copyButton{ nullptr };
    QToolButton* m_closeButton{ nullptr };
    bool m_busy{ false };
    QString m_baseStatus;

signals:
    void closeRequested();
    void textCopied(const QString& text);
};

} // namespace translate
