// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include <QStringList>
#include <QVector>
#include <QWidget>

class QBoxLayout;
class QButtonGroup;
class QStackedWidget;
class QToolButton;
class QVBoxLayout;

class FileNameEditor;
class ShortcutsWidget;
class GeneralConf;
class AiConfigWidget;
class TranslateConfigWidget;
class VisualsEditor;

// Settings shell: a coloured sidebar on the left, one scrolling page on the
// right. The palette comes from General/uiColor + General/contrastUiColor, so
// the dialog looks like the capture toolbar it configures.
class ConfigWindow : public QWidget
{
    Q_OBJECT
public:
    // Page order matches the order pages are added in the constructor.
    enum class Page
    {
        General = 0,
        Visuals = 1,
        Filename = 2,
        Shortcuts = 3,
        Ai = 4,
        Translate = 5,
    };

    explicit ConfigWindow(QWidget* parent = nullptr);

    // Show the settings window on `page` (used by the welcome wizard's
    // "Open settings" / "Open AI settings" buttons).
    void showPage(Page page);

signals:
    void updateChildren();

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    QStackedWidget* m_stack = nullptr;
    QButtonGroup* m_navGroup = nullptr;
    QVBoxLayout* m_navLayout = nullptr;
    QVector<QToolButton*> m_navButtons;
    QStringList m_navIcons;

    FileNameEditor* m_filenameEditor = nullptr;
    ShortcutsWidget* m_shortcuts = nullptr;
    GeneralConf* m_generalConfig = nullptr;
    VisualsEditor* m_visuals = nullptr;
    AiConfigWidget* m_aiConfig = nullptr;
    TranslateConfigWidget* m_translateConfig = nullptr;

    QWidget* buildSidebar();
    int addPage(const QString& title,
                const QString& iconName,
                QWidget* content);
    void initErrorIndicator(QWidget* page,
                            QBoxLayout* pageLayout,
                            QWidget* content);
    void applyTheme();
};
