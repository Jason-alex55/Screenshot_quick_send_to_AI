// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QVariantAnimation>
#include <QWidget>

class QLabel;
class QPlainTextEdit;
class QToolButton;

class PromptEditor final : public QWidget
{
    Q_OBJECT
public:
    PromptEditor(const QString& title, const QString& placeholder,
                 int limit, QWidget* parent);
    QPlainTextEdit* edit() const { return m_edit; }
    void setPrompt(const QString& text);

signals:
    void textEdited(const QString& text);

protected:
    void paintEvent(QPaintEvent*) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void updateText();
    QPlainTextEdit* m_edit;
    QLabel* m_count;
    QToolButton* m_clear;
    const int m_limit;
    int m_insertEnd = 0;
    QVariantAnimation m_focus;
};
