// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QString>

// Local AI provider configuration. Because AIShot is a local tool, the API
// key is stored in the local config file (not a system credential vault) per
// product decision.
class AiSettings
{
public:
    static AiSettings& instance();

    QString apiKey() const;
    void setApiKey(const QString& key);

    QString model() const;
    void setModel(const QString& model);

    QString baseUrl() const;
    void setBaseUrl(const QString& url);

    // Whether the API transport ("AI Chat" tab) is enabled. Disabled by
    // default; only the web providers (DeepSeek / Doubao) are shown then.
    bool aiChatEnabled() const;
    void setAiChatEnabled(bool enabled);

    // Whether a usable API configuration exists.
    bool isConfigured() const;

    static QString defaultBaseUrl();
    static QString defaultModel();

private:
    AiSettings();
    Q_DISABLE_COPY(AiSettings)
};
