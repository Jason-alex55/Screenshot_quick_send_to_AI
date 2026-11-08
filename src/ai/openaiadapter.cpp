// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "openaiadapter.h"

#include <QBuffer>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

namespace {
// Encode a QImage to a base64 data URL. JPEG keeps screenshot text readable
// and is small; no EXIF metadata is written.
QString encodeImage(const QImage& image)
{
    // JPEG encoding + base64 runs synchronously in the calling thread. Cap the
    // long edge so a 4K screenshot cannot stall the UI for a noticeable time.
    constexpr int kMaxEdge = 1600;
    QImage scaled = image;
    if (scaled.width() > kMaxEdge || scaled.height() > kMaxEdge) {
        scaled = scaled.scaled(kMaxEdge,
                               kMaxEdge,
                               Qt::KeepAspectRatio,
                               Qt::SmoothTransformation);
    }
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    scaled.save(&buffer, "JPEG", 85);
    buffer.close();
    return QStringLiteral("data:image/jpeg;base64,") +
           QString::fromLatin1(bytes.toBase64());
}
} // namespace

OpenAiCompatAdapter::OpenAiCompatAdapter(const QString& baseUrl,
                                         const QString& model,
                                         const QString& apiKey,
                                         QObject* parent)
  : ProviderAdapter(parent)
  , m_baseUrl(baseUrl)
  , m_model(model)
  , m_apiKey(apiKey)
{}

OpenAiCompatAdapter::~OpenAiCompatAdapter()
{
    // Abort any in-flight requests; the provider is being torn down.
    const auto handles = m_replies.keys();
    for (RequestHandle handle : handles) {
        if (m_replies.contains(handle)) {
            m_replies[handle]->abort();
        }
    }
}

void OpenAiCompatAdapter::setApiKey(const QString& apiKey)
{
    m_apiKey = apiKey;
}

void OpenAiCompatAdapter::setModel(const QString& model)
{
    m_model = model;
}

void OpenAiCompatAdapter::setBaseUrl(const QString& baseUrl)
{
    m_baseUrl = baseUrl;
}

RequestHandle OpenAiCompatAdapter::send(const ChatRequest& request)
{
    if (request.image.isNull()) {
        emit event(0, { ChatEventType::Failed, {},
                        QStringLiteral("No image to send.") });
        return 0;
    }
    if (m_apiKey.isEmpty()) {
        emit event(0,
                   { ChatEventType::Failed,
                     {},
                     QStringLiteral("API key is not configured.") });
        return 0;
    }

    // Defense in depth: AIShot.ini can be edited outside the settings UI.
    // Never send the Bearer token to a non-HTTPS / userinfo-crafted endpoint.
    const QUrl endpoint(m_baseUrl + QStringLiteral("/chat/completions"));
    if (!endpoint.isValid() ||
        endpoint.scheme() != QStringLiteral("https") ||
        endpoint.host().isEmpty() || !endpoint.userInfo().isEmpty()) {
        emit event(0,
                   { ChatEventType::Failed,
                     {},
                     QStringLiteral("Base URL must be a plain HTTPS endpoint.") });
        return 0;
    }

    const RequestHandle handle = m_nextHandle++;
    emit event(handle, { ChatEventType::Started, {}, {} });

    // Build the OpenAI-compatible request body.
    QJsonArray content;
    content.append(QJsonObject{ { QStringLiteral("type"),
                                  QStringLiteral("text") },
                                { QStringLiteral("text"), request.prompt } });
    content.append(
      QJsonObject{ { QStringLiteral("type"), QStringLiteral("image_url") },
                   { QStringLiteral("image_url"),
                     QJsonObject{ { QStringLiteral("url"),
                                    encodeImage(request.image) } } } });

    QJsonArray messages;
    messages.append(
      QJsonObject{ { QStringLiteral("role"), QStringLiteral("user") },
                   { QStringLiteral("content"), content } });

    QJsonObject body;
    body.insert(QStringLiteral("model"), m_model);
    body.insert(QStringLiteral("messages"), messages);
    body.insert(QStringLiteral("stream"), true);

    QNetworkRequest req(endpoint);
    req.setHeader(QNetworkRequest::ContentTypeHeader,
                  QStringLiteral("application/json"));
    req.setRawHeader("Authorization",
                     QStringLiteral("Bearer %1").arg(m_apiKey).toUtf8());

    QNetworkReply* reply =
      m_nam.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    m_replies.insert(handle, reply);
    m_buffers.insert(handle, QByteArray());

    connect(reply, &QNetworkReply::readyRead, this, [this, handle, reply]() {
        onReadyRead(handle, reply);
    });
    connect(reply, &QNetworkReply::finished, this, [this, handle, reply]() {
        onFinished(handle, reply);
    });

    return handle;
}

void OpenAiCompatAdapter::cancel(RequestHandle handle)
{
    if (!m_replies.contains(handle)) {
        return;
    }
    QNetworkReply* reply = m_replies.take(handle);
    m_buffers.remove(handle);
    reply->abort();
    emit event(handle, { ChatEventType::Cancelled, {}, {} });
}

void OpenAiCompatAdapter::onReadyRead(RequestHandle handle,
                                      QNetworkReply* reply)
{
    constexpr int kMaxBufferBytes = 1024 * 1024;
    QByteArray& buffer = m_buffers[handle];
    buffer += reply->readAll();
    if (buffer.size() > kMaxBufferBytes) {
        // A malformed or hostile stream must not grow the buffer without bound.
        qWarning() << "AIShot: SSE buffer limit exceeded, aborting request";
        reply->abort(); // onFinished() reports the failure
        return;
    }

    // Parse complete lines using a read offset. Removing bytes from the front
    // for every line was O(n^2) on a large chunk.
    int consumed = 0;
    for (;;) {
        const int newlineIndex = buffer.indexOf('\n', consumed);
        if (newlineIndex < 0) {
            break;
        }
        const QByteArray line =
          buffer.mid(consumed, newlineIndex - consumed).trimmed();
        consumed = newlineIndex + 1;
        if (!line.startsWith("data:")) {
            continue;
        }
        const QByteArray payload = line.mid(5).trimmed();
        if (payload == "[DONE]") {
            continue;
        }
        QJsonParseError err;
        const QJsonDocument doc = QJsonDocument::fromJson(payload, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            continue;
        }
        const QJsonArray choices =
          doc.object().value(QStringLiteral("choices")).toArray();
        if (choices.isEmpty()) {
            continue;
        }
        const QJsonObject delta =
          choices.first().toObject().value(QStringLiteral("delta")).toObject();
        const QString text =
          delta.value(QStringLiteral("content")).toString();
        if (!text.isEmpty()) {
            emit event(handle, { ChatEventType::Delta, text, {} });
        }
    }
    if (consumed > 0) {
        buffer.remove(0, consumed);
    }
}

void OpenAiCompatAdapter::onFinished(RequestHandle handle,
                                     QNetworkReply* reply)
{
    const bool cancelled = !m_replies.contains(handle);
    m_replies.remove(handle);
    m_buffers.remove(handle);

    if (cancelled) {
        // Already reported via cancel().
        reply->deleteLater();
        return;
    }

    if (reply->error() != QNetworkReply::NoError) {
        // Map transport/HTTP errors to a readable message. Never log the body,
        // which may contain request details.
        QString message;
        const int status = reply->attribute(
          QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 401) {
            message = QStringLiteral("Invalid API key (401).");
        } else if (status == 429) {
            message = QStringLiteral("Rate limited (429).");
        } else if (status >= 400) {
            message =
              QStringLiteral("Provider error (%1).").arg(status);
        } else {
            message = reply->errorString();
        }
        emit event(handle, { ChatEventType::Failed, {}, message });
    } else {
        emit event(handle, { ChatEventType::Completed, {}, {} });
    }

    reply->deleteLater();
}
