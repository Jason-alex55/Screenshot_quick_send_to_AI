// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QGroupBox>

class QListWidget;
class QPushButton;

class QuickCommandEditor : public QGroupBox
{
    Q_OBJECT
public:
    explicit QuickCommandEditor(QWidget* parent);
    void reload();

private:
    void edit(bool create);
    void removeSelected();
    void moveSelected(int delta);
    void updateActions();

    QListWidget* m_list;
    QPushButton* m_edit;
    QPushButton* m_remove;
    QPushButton* m_up;
    QPushButton* m_down;
};
