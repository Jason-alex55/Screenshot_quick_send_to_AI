// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

// A user-visible AI service: either one of the built-in official pages or
// a custom website added from Settings. Custom entries are stored in the ini
// as a small JSON array under General/customAiProviders.
struct AiProviderSpec
{
    QString id;       // stable key: "chatgpt", "deepseek", "doubao", or "custom-<hex>"
    QString name;     // tab label
    QString url;      // page to open
    bool builtIn{ false };
};

namespace ai {

QVector<AiProviderSpec> builtInProviders();

// Built-ins followed by the valid custom entries from the config.
QVector<AiProviderSpec> allProviders();

// Parses/serializes the customAiProviders config string. Malformed entries are
// skipped rather than failing the whole list.
QVector<AiProviderSpec> parseCustomProviders(const QString& json);
QString serializeCustomProviders(const QVector<AiProviderSpec>& providers);

// Only entries with builtIn == false.
QVector<AiProviderSpec> customProvidersFromConfig();
void saveCustomProviders(const QVector<AiProviderSpec>& providers);

// Accepts "example.com/chat", "https://..." (http/https only). Returns the
// canonical URL, or an empty string and sets `error` when it cannot be used.
QString normalizeWebsiteUrl(const QString& input, QString* error = nullptr);

// Display name fallback derived from a normalized URL ("www." stripped).
QString defaultProviderName(const QString& url);

// Unique "custom-<10 hex>" id not present in `existingIds`.
QString newCustomProviderId(const QStringList& existingIds);

} // namespace ai
