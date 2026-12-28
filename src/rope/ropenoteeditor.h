// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "ropestore.h"

#include <QDialog>
#include <QTimer>

class QLabel;
class QPlainTextEdit;

// A focusable tool window. The rope itself must remain non-activating.
class RopeNoteEditor : public QDialog
{
    Q_OBJECT
public:
    explicit RopeNoteEditor(const RopeNote& note, QWidget* parent);
    QString noteId() const { return m_original.id; }
    bool finish();
    void reject() override;

protected:
    void closeEvent(QCloseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    bool saveDraft();
    bool restoreOriginal();
    void status(const QString& text, bool error = false);

    RopeNote m_original;
    QString m_saved;
    QTimer m_delay;
    QPlainTextEdit* m_text;
    QLabel* m_status;
};
