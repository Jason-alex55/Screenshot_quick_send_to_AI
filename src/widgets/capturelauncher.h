// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2018 Alejandro Sirgo Rica & Contributors

#pragma once

#include <QDialog>
#include <QMap>
#include <QTimer>

QT_BEGIN_NAMESPACE
namespace Ui {
class CaptureLauncher;
}
QT_END_NAMESPACE

class QToolButton;

class CaptureLauncher : public QDialog
{
    Q_OBJECT

public:
    explicit CaptureLauncher(QDialog* parent = nullptr);
    ~CaptureLauncher();

private:
    Ui::CaptureLauncher* ui;
    QTimer* m_countdownTimer;
    int m_remainingSeconds;
    // Delay presets drawn as chips; the spin box still holds the real value so
    // any number of seconds stays possible.
    QMap<int, QToolButton*> m_delayChips;
    void updateDelayChips(int seconds);
    void connectCaptureSlots() const;
    void disconnectCaptureSlots() const;
    void updateCountdown();

private slots:
    void startCapture();
    void loadLastRegion();
    void onCaptureTaken(QPixmap const& p);
    void onCaptureFailed();
};
