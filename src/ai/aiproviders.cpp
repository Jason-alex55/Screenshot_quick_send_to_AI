// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ai/aiproviders.h"

#include "utils/confighandler.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>
#include <QUuid>
#include <QUrl>

namespace ai {

namespace {

constexpr int kMaxNameLength = 48;

bool validCustomId(const QString& id)
{
    static const QRegularExpression pattern(
      QStringLiteral("^custom-[A-Za-z0-9_-]{1,56}$"));
    return pattern.match(id).hasMatch();
}

} // namespace

QVector<AiProviderSpec> builtInProviders()
{
    return {
        { QStringLiteral("chatgpt"),
          QStringLiteral("ChatGPT"),
          QStringLiteral("https://chatgpt.com/"),
          true },
        { QStringLiteral("deepseek"),
          QStringLiteral("DeepSeek"),
          QStringLiteral("https://chat.deepseek.com"),
          true },
        { QStringLiteral("doubao"),
          QStringLiteral("豆包"),
          QStringLiteral("https://www.doubao.com/chat/"),
          true },
    };
}

QString normalizeWebsiteUrl(const QString& input, QString* error)
{
    const auto fail = [error](const QString& message) {
        if (error != nullptr) {
            *error = message;
        }
        return QString();
    };
    QString trimmed = input.trimmed();
    if (trimmed.isEmpty()) {
        return fail(QCoreApplication::translate("AiConfigWidget", "Please enter a website address"));
    }
    if (trimmed.contains(QRegularExpression(QStringLiteral("\\s")))) {
        return fail(QCoreApplication::translate("AiConfigWidget", "The address cannot contain spaces"));
    }
    if (!trimmed.contains(QStringLiteral("://"))) {
        trimmed.prepend(QStringLiteral("https://"));
    }
    const QUrl url(trimmed, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty()) {
        return fail(QCoreApplication::translate("AiConfigWidget", "That is not a valid website address"));
    }
    const QString scheme = url.scheme().toLower();
    if (scheme != QStringLiteral("http") && scheme != QStringLiteral("https")) {
        return fail(QCoreApplication::translate("AiConfigWidget", "Only http:// and https:// websites are supported"));
    }
    QUrl canonical = url;
    canonical.setScheme(scheme);
    canonical.setHost(url.host().toLower());
    // Setting the host/raw URL through each component keeps the path and query
    // exactly as the user wrote them; QUrl::toString would otherwise normalize
    // some characters in the host.
    const QString result = canonical.toString(QUrl::FullyEncoded);
    if (result.isEmpty()) {
        return fail(QCoreApplication::translate("AiConfigWidget", "That is not a valid website address"));
    }
    if (error != nullptr) {
        error->clear();
    }
    return result;
}

QString defaultProviderName(const QString& url)
{
    const QString host = QUrl(url).host();
    if (host.isEmpty()) {
        return QStringLiteral("Custom AI");
    }
    QString name = host;
    if (name.startsWith(QStringLiteral("www."), Qt::CaseInsensitive)) {
        name.remove(0, 4);
    }
    return name;
}

QString newCustomProviderId(const QStringList& existingIds)
{
    for (;;) {
        const QString hex =
          QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-'));
        const QString id = QStringLiteral("custom-") + hex.left(10);
        if (validCustomId(id) && !existingIds.contains(id)) {
            return id;
        }
    }
}

QVector<AiProviderSpec> parseCustomProviders(const QString& json)
{
    QVector<AiProviderSpec> result;
    const QString trimmed = json.trimmed();
    if (trimmed.isEmpty()) {
        return result;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8());
    if (!doc.isArray()) {
        return result;
    }
    QStringList seenIds;
    for (const QJsonValue& value : doc.array()) {
        if (!value.isObject()) {
            continue;
        }
        const QJsonObject object = value.toObject();
        const QString id = object.value(QStringLiteral("id")).toString().trimmed();
        if (!validCustomId(id) || seenIds.contains(id)) {
            continue;
        }
        QString parseError;
        const QString url =
          normalizeWebsiteUrl(object.value(QStringLiteral("url")).toString(),
                              &parseError);
        if (url.isEmpty()) {
            continue;
        }
        QString name = object.value(QStringLiteral("name")).toString().trimmed();
        if (name.isEmpty()) {
            name = defaultProviderName(url);
        }
        if (name.size() > kMaxNameLength) {
            name = name.left(kMaxNameLength);
        }
        seenIds.append(id);
        result.append({ id, name, url, false });
    }
    return result;
}

QString serializeCustomProviders(const QVector<AiProviderSpec>& providers)
{
    QJsonArray array;
    for (const AiProviderSpec& provider : providers) {
        if (provider.builtIn || !validCustomId(provider.id) ||
            provider.url.isEmpty()) {
            continue;
        }
        QJsonObject object;
        object.insert(QStringLiteral("id"), provider.id);
        object.insert(QStringLiteral("name"), provider.name);
        object.insert(QStringLiteral("url"), provider.url);
        array.append(object);
    }
    return QString::fromUtf8(
      QJsonDocument(array).toJson(QJsonDocument::Compact));
}

QVector<AiProviderSpec> customProvidersFromConfig()
{
    return parseCustomProviders(ConfigHandler().customAiProviders());
}

void saveCustomProviders(const QVector<AiProviderSpec>& providers)
{
    ConfigHandler().setCustomAiProviders(serializeCustomProviders(providers));
}

QVector<AiProviderSpec> allProviders()
{
    QVector<AiProviderSpec> result = builtInProviders();
    result += customProvidersFromConfig();
    return result;
}

} // namespace ai
