// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2020 Yurii Puchkov at Namecheap & Contributors

#pragma once

#include <QDialog>
#include <QKeySequence>
#include <QObject>

class QVBoxLayout;
class QLabel;

class SetShortcutDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SetShortcutDialog(QDialog* parent = nullptr,
                               const QString& shortcutName = "");
    const QKeySequence& shortcut();

public:
    void keyPressEvent(QKeyEvent*) override;
    void keyReleaseEvent(QKeyEvent* event) override;

private slots:
    void accept() override;
    void reject() override;

private:
    void startCapture();
    void updatePreview();

    QVBoxLayout* m_layout;
    QLabel* m_preview = nullptr;
    QKeySequence m_ks;
    // Set once a real (non-modifier) key has been pressed. Releasing a modifier
    // on its own must NOT confirm the dialog: that produced values like
    // "Alt+" which are not valid shortcuts.
    bool m_gotKey = false;
};
