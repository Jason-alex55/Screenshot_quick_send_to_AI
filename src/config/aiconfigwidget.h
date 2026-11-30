// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QWidget>

class QLabel;
class QPushButton;
class QRadioButton;
class QCheckBox;
class QLineEdit;

// AI settings tab. The API transport was rolled back (every capture now goes
// through the providers' own web pages), so this tab only carries what is left
// to configure: which service receives the screenshots by default, a shortcut
// to open that page for signing in, and a way to replay the onboarding guide.
class AiConfigWidget : public QWidget
{
    Q_OBJECT
public:
    explicit AiConfigWidget(QWidget* parent = nullptr);

public slots:
    void updateComponents();

private:
    QString selectedProviderId() const;
    void applyProviderChoice();

    QRadioButton* m_deepSeekRadio = nullptr;
    QRadioButton* m_doubaoRadio = nullptr;
    QPushButton* m_signInButton = nullptr;
    QLabel* m_statusLabel = nullptr;
    // "Send it for me": press the page's own Send control right after the
    // screenshot is attached, instead of leaving it in the composer.
    QCheckBox* m_autoSendCheck = nullptr;
    QLabel* m_autoSendHint = nullptr;
    // The question typed into the chat box together with every screenshot.
    QLineEdit* m_promptEdit = nullptr;
};
