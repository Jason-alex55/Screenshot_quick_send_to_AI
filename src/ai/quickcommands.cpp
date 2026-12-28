// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "quickcommands.h"
#include "utils/confighandler.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace ai {

static QList<QuickCommand> defaults()
{
    const auto tr = [](const char* text) {
        return QCoreApplication::translate("QuickCommands", text);
    };
    return {
        { "explain", tr("Explain image"), { tr("Explain the main content of this image.") } },
        { "debug", tr("Analyze error"), { tr("Find the cause of this error and suggest steps to fix it.") } },
        { "summary", tr("Summarize"), { tr("Summarize this screenshot in three key points.") } },
        { "table", tr("Extract table"), { tr("Turn the data in this screenshot into a copyable table.") } },
        { "reply", tr("Draft a reply"), { tr("Write a short, natural reply to this conversation.") } }
    };
}

QList<QuickCommand> quickCommands()
{
    const auto doc = QJsonDocument::fromJson(ConfigHandler().aiQuickCommands().toUtf8());
    if (!doc.isArray()) {
        return defaults();
    }
    QList<QuickCommand> commands;
    QSet<QString> ids;
    for (const auto& value : doc.array()) {
        const auto obj = value.toObject();
        QuickCommand cmd;
        cmd.id = obj.value("id").toString().trimmed();
        cmd.name = obj.value("name").toString().trimmed();
        cmd.question.prompt = obj.value("prompt").toString().trimmed();
        if (cmd.id.isEmpty() || ids.contains(cmd.id) || cmd.name.isEmpty() ||
            cmd.question.prompt.isEmpty()) {
            continue;
        }
        ids.insert(cmd.id);
        cmd.question.providerId = obj.value("provider").toString();
        const auto mode = obj.value("send").toString();
        if (mode == "auto") {
            cmd.question.mode = SendMode::Automatic;
        } else if (mode == "manual") {
            cmd.question.mode = SendMode::Manual;
        }
        commands.append(cmd);
    }
    return commands;
}

void saveQuickCommands(const QList<QuickCommand>& commands)
{
    QJsonArray array;
    for (const auto& cmd : commands) {
        const auto& q = cmd.question;
        const QString mode = q.mode == SendMode::Automatic ? "auto" :
                             q.mode == SendMode::Manual ? "manual" : "inherit";
        array.append(QJsonObject{ { "id", cmd.id }, { "name", cmd.name },
                                  { "provider", q.providerId }, { "prompt", q.prompt },
                                  { "send", mode } });
    }
    ConfigHandler().setAiQuickCommands(
      QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact)));
}

Question resolveQuestion(Question question)
{
    ConfigHandler config;
    question.prompt = question.prompt.trimmed();
    if (question.prompt.isEmpty()) {
        question.prompt = config.aiScreenshotPrompt();
    }
    if (question.mode == SendMode::Inherit) {
        question.mode = config.autoSendAiScreenshot() ? SendMode::Automatic
                                                       : SendMode::Manual;
    }
    return question;
}

} // namespace ai
