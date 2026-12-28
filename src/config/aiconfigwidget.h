// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QHash>
#include <QWidget>

class QButtonGroup;
class QCheckBox;
class QLabel;
class QLineEdit;
class PromptEditor;
class QPushButton;
class QRadioButton;
class QVBoxLayout;

// AI settings tab:
//   * pick the default AI service (built-in DeepSeek / Doubao, or any custom
//     website the user added) and open it to sign in;
//   * manage custom AI websites (name + URL);
//   * the optional question typed together with every screenshot and whether
//     the page's own Send button is pressed automatically.
class AiConfigWidget : public QWidget
{
    Q_OBJECT
public:
    explicit AiConfigWidget(QWidget* parent = nullptr);

public slots:
    void updateComponents();

private:
    QString selectedProviderId() const;
    void applyProviderChoice(const QString& providerId);
    void rebuildProviderList();
    void rebuildCustomList();
    void refreshSelectionUi();
    void addCustomProvider();
    void removeCustomProvider(const QString& providerId);

    QButtonGroup* m_providerGroup = nullptr;
    QVBoxLayout* m_providerListLayout = nullptr;
    QHash<QString, QRadioButton*> m_providerRadios;
    QHash<QString, QString> m_providerNames;
    QPushButton* m_signInButton = nullptr;
    QLabel* m_statusLabel = nullptr;

    // "Send it for me": press the page's own Send control right after the
    // screenshot is attached, instead of leaving it in the composer.
    QCheckBox* m_autoSendCheck = nullptr;
    QCheckBox* m_quickInput = nullptr;
    // The question typed into the chat box together with every screenshot.
    PromptEditor* m_promptEdit = nullptr;

    QLineEdit* m_customNameEdit = nullptr;
    QLineEdit* m_customUrlEdit = nullptr;
    QPushButton* m_addCustomButton = nullptr;
    QLabel* m_customErrorLabel = nullptr;
    QVBoxLayout* m_customListLayout = nullptr;
};
