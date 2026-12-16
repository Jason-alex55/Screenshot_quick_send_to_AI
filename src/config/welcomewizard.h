// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QDialog>
#include <QList>

class QButtonGroup;
class QCheckBox;
class QLabel;
class QMovie;
class QPushButton;
class QRadioButton;
class QStackedWidget;

// First-run onboarding. Four pages:
//   1. what AIShot does and the three steps to use it
//   2. the rope: hang shots on it, plus an on/off switch
//   3. pick the default AI service (DeepSeek / Doubao)
//   4. confirm the capture hotkey and sign in to the chosen service
//
// The dialog only collects choices. Opening the sign-in page and the config
// window is left to the caller through signInRequested() /
// shortcutChangeRequested(), because both need the running Flameshot instance.
class WelcomeWizard : public QDialog
{
    Q_OBJECT
public:
    explicit WelcomeWizard(QWidget* parent = nullptr);

    // Provider id picked on page 3 (a built-in or a custom AI website).
    QString selectedProviderId() const;
    QString selectedProviderName() const;

signals:
    // The user wants to sign in to `providerId`'s web page.
    void signInRequested(const QString& providerId);

protected:
    void showEvent(QShowEvent* event) override;

private:
    QWidget* buildWelcomePage();
    QWidget* buildRopePage();
    QWidget* buildProviderPage();
    QWidget* buildSignInPage();

    // The demo clip shown under the three steps. Returns nullptr when neither a
    // tutorial.gif nor a tutorial.mp4 is available next to the executable.
    QWidget* buildTutorialSection();
    // Inline GIF label sized exactly like the page-1 demo clip (never
    // upscaled). Returns nullptr when the file is missing or not a movie.
    // `movie` receives the player so the caller can pause it off-page.
    QWidget* buildGifWidget(const QString& fileName, QMovie** movie);
    // Absolute path (or qrc path) of a media file: embedded resource first, then
    // <exe dir>/media/. Empty when it is missing.
    QString mediaAsset(const QString& fileName) const;

    void goNext();
    void goBack();
    void refreshFooter();

    QStackedWidget* m_pages = nullptr;
    QWidget* m_welcomePage = nullptr;
    QWidget* m_ropePage = nullptr;
    QMovie* m_tutorialMovie = nullptr;
    QMovie* m_ropeMovie = nullptr;
    QCheckBox* m_ropeCheck = nullptr;
    QButtonGroup* m_providerGroup = nullptr;
    QList<QRadioButton*> m_providerRadios;
    QLabel* m_hotkeyValue = nullptr;
    QLabel* m_signInHint = nullptr;
    QPushButton* m_signInButton = nullptr;
    QPushButton* m_backButton = nullptr;
    QPushButton* m_nextButton = nullptr;
    QPushButton* m_skipButton = nullptr;

    void updateHotkeyLabel();
};
