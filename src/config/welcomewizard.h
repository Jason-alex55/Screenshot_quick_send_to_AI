// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QDialog>

class QCheckBox;
class QLabel;
class QMovie;
class QPushButton;
class QStackedWidget;

// First-run onboarding. Four pages:
//   1. what AIShot does, the three steps, the capture hotkey, the toolbar
//      tools and a shortcut to the toolbar-button settings
//   2. customise the AI you use: what the AI settings page offers, a
//      screenshot of it and a button that opens it
//   3. translation: configure an API or download a local model, with a
//      screenshot of the translation settings page and a button that opens it
//   4. pin a shot on the desktop or hang it on the rope, plus the rope switch
//
// The dialog only collects choices. Opening the settings window is left to the
// caller through settingsRequested() / aiSettingsRequested() /
// translateSettingsRequested(), because it needs the running Flameshot
// instance.
class WelcomeWizard : public QDialog
{
    Q_OBJECT
public:
    explicit WelcomeWizard(QWidget* parent = nullptr);

signals:
    // Open Settings on the page that controls the toolbar buttons.
    void settingsRequested();
    // Open Settings on the AI page.
    void aiSettingsRequested();
    // Open Settings on the translation page.
    void translateSettingsRequested();

protected:
    void showEvent(QShowEvent* event) override;

private:
    QWidget* buildWelcomePage();
    QWidget* buildToolStrip(QWidget* parent);
    QWidget* buildAiPage();
    QWidget* buildTranslatePage();
    QWidget* buildPinRopePage();

    // Inline GIF label sized exactly like the other page media (never
    // upscaled). Returns nullptr when the file is missing or not a movie.
    // `movie` receives the player so the caller can pause it off-page.
    QWidget* buildGifWidget(const QString& fileName, QMovie** movie);
    // Still screenshot (PNG) scaled down to fit the wizard column. Returns
    // nullptr when the file is missing.
    QWidget* buildScreenshotWidget(const QString& fileName);
    // Absolute path (or qrc path) of a media file: embedded resource first, then
    // <exe dir>/media/. Empty when it is missing.
    QString mediaAsset(const QString& fileName) const;

    QString stepsHtml() const;

    void goNext();
    void goBack();
    void refreshFooter();

    QStackedWidget* m_pages = nullptr;
    QWidget* m_welcomePage = nullptr;
    QWidget* m_aiPage = nullptr;
    QWidget* m_ropePage = nullptr;
    QWidget* m_translatePage = nullptr;
    QMovie* m_ropeMovie = nullptr;
    QCheckBox* m_ropeCheck = nullptr;
    QLabel* m_hotkeyValue = nullptr;
    QLabel* m_stepsLabel = nullptr;
    QPushButton* m_backButton = nullptr;
    QPushButton* m_nextButton = nullptr;
    QPushButton* m_skipButton = nullptr;

    void updateHotkeyLabel();
};
