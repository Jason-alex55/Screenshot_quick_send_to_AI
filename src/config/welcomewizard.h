// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QDialog>

class QCheckBox;
class QLabel;
class QMovie;
class QPushButton;
class QStackedWidget;

// First-run onboarding. Two pages at one fixed size:
//   1. what AIShot does, the three steps with the capture hotkey, the
//      toolbar tools, a shortcut to the toolbar-button settings and a hint
//      about opening Settings from the taskbar tray icon
//   2. pin a shot on the desktop or hang it on the rope, plus the rope switch
//
// The dialog only collects choices. Opening the settings window is left to the
// caller through settingsRequested() / finishAndOpenSettingsRequested(),
// because it needs the running Flameshot instance.
class WelcomeWizard : public QDialog
{
    Q_OBJECT
public:
    explicit WelcomeWizard(QWidget* parent = nullptr);

signals:
    // Open Settings on the page that controls the toolbar buttons.
    void settingsRequested();
    // Finish the guide and open Settings (used by the last-page button).
    void finishAndOpenSettingsRequested();

protected:
    void showEvent(QShowEvent* event) override;

private:
    QWidget* buildWelcomePage();
    QWidget* buildToolStrip(QWidget* parent);
    QWidget* buildPinRopePage();

    // Inline GIF label sized to fit the page media slot (never upscaled).
    // Returns nullptr when the file is missing or not a movie. `movie`
    // receives the player so the caller can pause it off-page.
    QWidget* buildGifWidget(const QString& fileName, QMovie** movie);
    // Absolute path (or qrc path) of a media file: embedded resource first, then
    // <exe dir>/media/. Empty when it is missing.
    QString mediaAsset(const QString& fileName) const;

    QString stepsHtml() const;

    void goNext();
    void goBack();
    void refreshFooter();

    QStackedWidget* m_pages = nullptr;
    QWidget* m_welcomePage = nullptr;
    QWidget* m_ropePage = nullptr;
    QMovie* m_ropeMovie = nullptr;
    QCheckBox* m_ropeCheck = nullptr;
    QLabel* m_hotkeyValue = nullptr;
    QLabel* m_stepsLabel = nullptr;
    QPushButton* m_backButton = nullptr;
    QPushButton* m_nextButton = nullptr;
    QPushButton* m_skipButton = nullptr;

    void updateHotkeyLabel();
};
