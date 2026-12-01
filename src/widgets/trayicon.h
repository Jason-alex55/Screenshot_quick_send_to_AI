#include <QSystemTrayIcon>

#pragma once

class QAction;

class TrayIcon : public QSystemTrayIcon
{
    Q_OBJECT
public:
    TrayIcon(QObject* parent = nullptr);
    virtual ~TrayIcon();

private:
    void initTrayIcon();
    void initMenu();

    void startGuiCapture();
    // Pops the tray menu up at the cursor and, on Windows, makes sure it owns
    // the foreground so a click elsewhere actually dismisses it.
    void showMenu();

    QMenu* m_menu;
    QAction* m_launcherAction;
    QAction* m_versionAction;
};
