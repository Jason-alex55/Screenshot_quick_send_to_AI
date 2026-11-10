// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QDialog>

class QLabel;
class QPushButton;
class QRadioButton;
class QStackedWidget;

// First-run onboarding. Three pages:
//   1. what AIShot does and the three steps to use it
//   2. pick the default AI service (DeepSeek / Doubao)
//   3. confirm the capture hotkey and sign in to the chosen service
//
// The dialog only collects choices. Opening the sign-in page and the config
// window is left to the caller through signInRequested() /
// shortcutChangeRequested(), because both need the running Flameshot instance.
class WelcomeWizard : public QDialog
{
    Q_OBJECT
public:
    explicit WelcomeWizard(QWidget* parent = nullptr);

    // "deepseek" or "doubao" - the service picked on page 2.
    QString selectedProviderId() const;
    QString selectedProviderName() const;

signals:
    // The user wants to sign in to `providerId`'s web page.
    void signInRequested(const QString& providerId);

protected:
    void showEvent(QShowEvent* event) override;

private:
    QWidget* buildWelcomePage();
    QWidget* buildProviderPage();
    QWidget* buildSignInPage();

    void goNext();
    void goBack();
    void refreshFooter();

    QStackedWidget* m_pages = nullptr;
    QRadioButton* m_deepSeekRadio = nullptr;
    QRadioButton* m_doubaoRadio = nullptr;
    QLabel* m_hotkeyValue = nullptr;
    QLabel* m_signInHint = nullptr;
    QPushButton* m_signInButton = nullptr;
    QPushButton* m_backButton = nullptr;
    QPushButton* m_nextButton = nullptr;
    QPushButton* m_skipButton = nullptr;

    void updateHotkeyLabel();
};
