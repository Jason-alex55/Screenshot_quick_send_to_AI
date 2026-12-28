// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QHash>
#include <QString>
#include <QVector>

#include <utility>

namespace translate {

struct DeepSeekConfig
{
    QString apiKey;
    QString baseUrl{ QStringLiteral("https://api.deepseek.com") };
    QString model{ QStringLiteral("deepseek-chat") };
    int timeoutMs{ 25000 };
    QString domain;
};

struct DeepSeekResult
{
    bool ok{ false };
    QString error;
    QHash<int, QString> translations; // group id -> translation (resolved ids only)
    qint64 requestMs{ 0 };
};

// "https://api.deepseek.com" -> "https://api.deepseek.com/chat/completions".
// A base URL that already carries /chat/completions is kept as is; "/v1" is
// accepted too, since DeepSeek serves both forms.
QString deepSeekEndpoint(const QString& baseUrl);

// Parses the assistant message content (a JSON object mapping id -> text).
// Fenced code blocks and surrounding prose are tolerated; only non-empty
// string values for requested ids are kept. Returns false with `error` when
// nothing usable could be parsed.
bool parseDeepSeekContent(const QString& content,
                          const QVector<int>& requestedIds,
                          QHash<int, QString>* translations,
                          QString* error);

// Blocking translation call. Meant for a worker thread: it creates its own
// QNetworkAccessManager and spins a local event loop until the reply or the
// timeout arrives. `items` are (group id, source text) pairs.
DeepSeekResult translateWithDeepSeek(const QString& direction,
                                     const QVector<QPair<int, QString>>& items,
                                     const DeepSeekConfig& config);

} // namespace translate
