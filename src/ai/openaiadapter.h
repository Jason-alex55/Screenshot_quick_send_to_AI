// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "ai/provideradapter.h"

#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QHash>

class QNetworkReply;

// OpenAI-compatible streaming chat adapter. Talks to any provider that exposes
// the Chat Completions endpoint (DeepSeek, Doubao/Volcengine Ark, ...) with
// base64 inline images and SSE streaming.
class OpenAiCompatAdapter final : public ProviderAdapter
{
    Q_OBJECT

public:
    // `baseUrl` is the endpoint prefix WITHOUT the trailing path, e.g.
    // "https://api.deepseek.com". The full URL is baseUrl + "/chat/completions".
    explicit OpenAiCompatAdapter(const QString& baseUrl,
                                 const QString& model,
                                 const QString& apiKey,
                                 QObject* parent = nullptr);
    ~OpenAiCompatAdapter() override;

    RequestHandle send(const ChatRequest& request) override;
    void cancel(RequestHandle handle) override;

    void setApiKey(const QString& apiKey);
    void setModel(const QString& model);
    void setBaseUrl(const QString& baseUrl);

private:
    void onFinished(RequestHandle handle, QNetworkReply* reply);
    void onReadyRead(RequestHandle handle, QNetworkReply* reply);

    QString m_baseUrl;
    QString m_model;
    QString m_apiKey;
    QNetworkAccessManager m_nam;
    QHash<RequestHandle, QNetworkReply*> m_replies;
    // Accumulated SSE buffer per request.
    QHash<RequestHandle, QByteArray> m_buffers;
    RequestHandle m_nextHandle = 1;
};
