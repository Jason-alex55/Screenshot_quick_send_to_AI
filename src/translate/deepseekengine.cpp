// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "deepseekengine.h"
#include "translationpolicy.h"

#include "textanalysis.h"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

namespace translate {

namespace {

QString targetLanguagePrompt(const QString& direction)
{
    if (direction == QStringLiteral("zh-en")) {
        return QStringLiteral("English");
    }
    if (direction == QStringLiteral("en-zh")) {
        return QStringLiteral("Simplified Chinese (简体中文)");
    }
    if (direction == QStringLiteral("zh-ja")) {
        return QStringLiteral("Japanese (日本語)");
    }
    if (direction == QStringLiteral("ja-zh")) {
        return QStringLiteral("Simplified Chinese (简体中文)");
    }
    return QStringLiteral("English");
}

QString stripCodeFences(const QString& raw)
{
    QString text = raw.trimmed();
    if (!text.startsWith(QStringLiteral("```"))) {
        return text;
    }
    const int firstNewline = text.indexOf(QLatin1Char('\n'));
    if (firstNewline < 0) {
        return text;
    }
    text = text.mid(firstNewline + 1);
    const int closing = text.lastIndexOf(QStringLiteral("```"));
    if (closing >= 0) {
        text = text.left(closing);
    }
    return text.trimmed();
}

QString extractServerError(const QByteArray& payload)
{
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error == QJsonParseError::NoError && doc.isObject()) {
        const QJsonObject obj = doc.object();
        const QJsonObject error = obj.value(QStringLiteral("error")).toObject();
        const QString message = error.value(QStringLiteral("message")).toString();
        if (!message.isEmpty()) {
            return message;
        }
        const QString direct = obj.value(QStringLiteral("message")).toString();
        if (!direct.isEmpty()) {
            return direct;
        }
    }
    return QString::fromUtf8(payload).trimmed().left(200);
}

} // namespace

QString deepSeekEndpoint(const QString& baseUrl)
{
    QString base = baseUrl.trimmed();
    while (base.endsWith(QLatin1Char('/'))) {
        base.chop(1);
    }
    if (base.isEmpty()) {
        base = QStringLiteral("https://api.deepseek.com");
    }
    if (base.endsWith(QStringLiteral("/chat/completions"))) {
        return base;
    }
    return base + QStringLiteral("/chat/completions");
}

bool parseDeepSeekContent(const QString& content,
                          const QVector<int>& requestedIds,
                          QHash<int, QString>* translations,
                          QString* error)
{
    if (translations != nullptr) {
        translations->clear();
    }
    auto fail = [&](const QString& message) {
        if (error != nullptr) {
            *error = message;
        }
        return false;
    };
    QString text = stripCodeFences(content);
    // Tolerate a short leading/trailing sentence around the object.
    const int open = text.indexOf(QLatin1Char('{'));
    const int close = text.lastIndexOf(QLatin1Char('}'));
    if (open < 0 || close <= open) {
        return fail(QStringLiteral("DeepSeek 返回内容不是 JSON 对象"));
    }
    text = text.mid(open, close - open + 1);
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return fail(QStringLiteral("DeepSeek 返回的 JSON 无法解析：%1")
                      .arg(parseError.errorString()));
    }
    const QJsonObject obj = doc.object();
    QHash<int, QString> parsed;
    for (int id : requestedIds) {
        const QJsonValue value = obj.value(QString::number(id));
        if (value.isString()) {
            const QString translated = value.toString().trimmed();
            if (!translated.isEmpty()) {
                parsed.insert(id, translated);
            }
        }
    }
    if (parsed.isEmpty()) {
        return fail(QStringLiteral("DeepSeek 返回内容中没有可用的译文"));
    }
    if (translations != nullptr) {
        *translations = parsed;
    }
    if (error != nullptr) {
        error->clear();
    }
    return true;
}

DeepSeekResult translateWithDeepSeek(const QString& direction,
                                     const QVector<QPair<int, QString>>& items,
                                     const DeepSeekConfig& config)
{
    DeepSeekResult result;
    QElapsedTimer clock;
    clock.start();
    if (config.apiKey.trimmed().isEmpty()) {
        result.error = QStringLiteral("未填写 DeepSeek API Key");
        return result;
    }
    if (items.isEmpty()) {
        result.ok = true;
        return result;
    }

    QJsonObject input;
    QVector<int> ids;
    ids.reserve(items.size());
    for (const auto& item : items) {
        ids.append(item.first);
        input.insert(QString::number(item.first), ProtectedText(item.second).masked());
    }

    const QString target = targetLanguagePrompt(direction);
    const QString systemPrompt =
      QStringLiteral("You are a professional translation engine. Translate every "
                     "string value of the JSON object from the user into %1. "
                     "These are OCR paragraphs of one screenshot (likely %2), in "
                     "numeric key order. Use nearby entries to resolve ambiguous "
                     "terms consistently. Keep button labels short, headings concise "
                     "and prose natural. Translate only the text of each entry. "
                     "Never add examples, complete missing OCR text or move details "
                     "between entries. Preserve each "
                     "[[AISHOT_n]] placeholder exactly once in its own entry. "
                     "Keep the meaning, tone, numbers, punctuation and formatting; "
                     "do not add, remove, merge or split entries and do not explain. "
                     "Reply with a single JSON object only: the same keys as the "
                     "input object, each value replaced by its translation.")
        .arg(target, config.domain.isEmpty() ? translationDomain(items) : config.domain);
    const QByteArray userContent = QJsonDocument(input).toJson(QJsonDocument::Compact);

    QJsonArray messages;
    {
        QJsonObject systemMessage;
        systemMessage.insert(QStringLiteral("role"), QStringLiteral("system"));
        systemMessage.insert(QStringLiteral("content"), systemPrompt);
        messages.append(systemMessage);
        QJsonObject userMessage;
        userMessage.insert(QStringLiteral("role"), QStringLiteral("user"));
        userMessage.insert(QStringLiteral("content"), QString::fromUtf8(userContent));
        messages.append(userMessage);
    }
    QJsonObject body;
    body.insert(QStringLiteral("model"),
                config.model.trimmed().isEmpty() ? QStringLiteral("deepseek-chat")
                                                : config.model.trimmed());
    body.insert(QStringLiteral("messages"), messages);
    body.insert(QStringLiteral("temperature"), 0.0);
    body.insert(QStringLiteral("stream"), false);
    {
        QJsonObject responseFormat;
        responseFormat.insert(QStringLiteral("type"), QStringLiteral("json_object"));
        body.insert(QStringLiteral("response_format"), responseFormat);
    }

    const QUrl url(deepSeekEndpoint(config.baseUrl));
    if (!url.isValid() || url.scheme().isEmpty() || url.host().isEmpty()) {
        result.error = QStringLiteral("DeepSeek 接口地址无效：%1").arg(config.baseUrl);
        return result;
    }

    QNetworkAccessManager manager;
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    request.setRawHeader("Authorization",
                         QByteArrayLiteral("Bearer ") + config.apiKey.trimmed().toUtf8());
    request.setRawHeader("Accept", QByteArrayLiteral("application/json"));
    request.setTransferTimeout(qMax(1000, config.timeoutMs));

    QNetworkReply* reply =
      manager.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    if (reply == nullptr) {
        result.error = QStringLiteral("无法创建 DeepSeek 请求");
        return result;
    }

    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    if (!reply->isFinished()) {
        loop.exec();
    }
    const int httpStatus =
      reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray payload = reply->readAll();
    const bool networkFailed = reply->error() != QNetworkReply::NoError;
    const QString networkError = reply->errorString();
    reply->deleteLater();

    result.requestMs = clock.elapsed();
    if (networkFailed || httpStatus < 200 || httpStatus >= 300) {
        const QString serverMessage = extractServerError(payload);
        if (httpStatus > 0 && (httpStatus < 200 || httpStatus >= 300)) {
            result.error = QStringLiteral("DeepSeek 返回 HTTP %1%2")
                             .arg(httpStatus)
                             .arg(serverMessage.isEmpty()
                                    ? QString()
                                    : QStringLiteral("：") + serverMessage);
        } else {
            result.error = QStringLiteral("DeepSeek 请求失败：%1").arg(networkError);
        }
        return result;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        result.error = QStringLiteral("DeepSeek 响应不是合法 JSON");
        return result;
    }
    const QJsonArray choices = doc.object().value(QStringLiteral("choices")).toArray();
    if (choices.isEmpty()) {
        result.error = QStringLiteral("DeepSeek 响应里没有 choices");
        return result;
    }
    const QJsonObject message =
      choices.first().toObject().value(QStringLiteral("message")).toObject();
    const QString content = message.value(QStringLiteral("content")).toString();
    if (content.trimmed().isEmpty()) {
        result.error = QStringLiteral("DeepSeek 返回内容为空");
        return result;
    }
    QString parseMessage;
    if (!parseDeepSeekContent(content, ids, &result.translations, &parseMessage)) {
        result.error = parseMessage;
        result.translations.clear();
        return result;
    }
    // Invalid or missing placeholders are handled by the existing per-item
    // fallback. Never paint a placeholder or a corrupted path on the image.
    for (const auto& item : items) {
        auto it = result.translations.find(item.first);
        if (it == result.translations.end()) continue;
        it.value() = ProtectedText(item.second).restore(it.value());
        if (it.value().isEmpty()) result.translations.erase(it);
    }
    result.ok = true;
    return result;
}

} // namespace translate
