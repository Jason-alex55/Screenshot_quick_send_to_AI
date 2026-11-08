// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QWidget>

class QLineEdit;
class QPushButton;
class QLabel;
class QCheckBox;

// AI settings tab: configure the "AI Chat" (API) transport, which uses a
// generic OpenAI-compatible endpoint + API key. It also provides quick links
// to sign in to the DeepSeek / Doubao web providers.
class AiConfigWidget : public QWidget
{
    Q_OBJECT
public:
    explicit AiConfigWidget(QWidget* parent = nullptr);

public slots:
    void updateComponents();

private:
    void saveApiKey();
    void saveBaseUrl();
    void saveModel();
    void openDeepSeekWeb();
    void openDoubaoWeb();
    void onChatEnabledToggled(bool enabled);

    QCheckBox* m_chatEnabledCheck;
    QLineEdit* m_apiKeyEdit;
    QLineEdit* m_baseUrlEdit;
    QLineEdit* m_modelEdit;
    QLabel* m_statusLabel;
};
