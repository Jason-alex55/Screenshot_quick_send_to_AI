// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "aisettings.h"

#include "utils/confighandler.h"

#include <QSettings>

namespace {
QSettings settings()
{
    // Same ini ConfigHandler uses, so portable folders (config beside the
    // exe) keep the AI settings in the same file as everything else.
    return QSettings(ConfigHandler().configFilePath(), QSettings::IniFormat);
}
} // namespace

AiSettings::AiSettings() = default;

AiSettings& AiSettings::instance()
{
    static AiSettings s;
    return s;
}

QString AiSettings::apiKey() const
{
    return settings().value(QStringLiteral("AI/apiKey")).toString();
}

void AiSettings::setApiKey(const QString& key)
{
    settings().setValue(QStringLiteral("AI/apiKey"), key);
}

QString AiSettings::model() const
{
    return settings()
      .value(QStringLiteral("AI/model"), defaultModel())
      .toString();
}

void AiSettings::setModel(const QString& model)
{
    settings().setValue(QStringLiteral("AI/model"), model);
}

QString AiSettings::baseUrl() const
{
    return settings()
      .value(QStringLiteral("AI/baseUrl"), defaultBaseUrl())
      .toString();
}

void AiSettings::setBaseUrl(const QString& url)
{
    settings().setValue(QStringLiteral("AI/baseUrl"), url);
}

bool AiSettings::aiChatEnabled() const
{
    return settings().value(QStringLiteral("AI/aiChatEnabled"), false).toBool();
}

void AiSettings::setAiChatEnabled(bool enabled)
{
    settings().setValue(QStringLiteral("AI/aiChatEnabled"), enabled);
}

bool AiSettings::isConfigured() const
{
    return !apiKey().isEmpty();
}

QString AiSettings::defaultBaseUrl()
{
    return QStringLiteral("https://api.deepseek.com");
}

QString AiSettings::defaultModel()
{
    return QStringLiteral("deepseek-flash");
}
