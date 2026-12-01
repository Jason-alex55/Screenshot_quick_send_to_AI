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

    // Target of the Windows low-level mouse hook: closes the menu when the
    // next click lands outside of it and hands that click to the window
    // underneath (see trayicon.cpp).
    void handleGlobalMouseDown();

    // Rounds the tray menu's window corners: the menu stays a plain popup, so
    // the corners are cut with a mask instead.
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void initTrayIcon();
    void initMenu();

    void startGuiCapture();
    // Pops the menu up at the cursor without taking the foreground (see
    // trayicon.cpp).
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
