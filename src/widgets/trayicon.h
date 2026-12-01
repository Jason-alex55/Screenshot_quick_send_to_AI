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

    // Rounds the tray menu's window corners: the menu stays a plain popup, so
    // the corners are cut with a mask instead (see trayicon.cpp).
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void initTrayIcon();
    void initMenu();

    void startGuiCapture();

    QMenu* m_menu;
    QAction* m_launcherAction;
    QAction* m_versionAction;
};
