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
    void startDelayedCapture(int seconds);

    QMenu* m_menu;
    QAction* m_launcherAction;
    QAction* m_versionAction;
};
