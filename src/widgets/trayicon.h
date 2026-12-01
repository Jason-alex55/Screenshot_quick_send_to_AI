#include <QSystemTrayIcon>

#pragma once

class QAction;
class QMenu;

class TrayIcon : public QSystemTrayIcon
{
    Q_OBJECT
public:
    TrayIcon(QObject* parent = nullptr);
    virtual ~TrayIcon();

    // Target of the Windows low-level mouse hook that closes the tray menu
    // when the next click lands outside of it (see trayicon.cpp).
    void handleGlobalMouseDown();

private:
    void initTrayIcon();
    void initMenu();

    void startGuiCapture();
    // Pops the tray menu up at the cursor. The menu is shown by hand instead
    // of through setContextMenu(), so the mouse hook can watch it.
    void showMenu();
    void installMenuHook();
    void removeMenuHook();

    QMenu* m_menu;
    QAction* m_launcherAction;
    QAction* m_versionAction;
    // Set when the hook hid the menu, so the tray icon's Context signal (which
    // arrives right after the same click) does not reopen it.
    qint64 m_lastMenuHideMs = 0;
};
