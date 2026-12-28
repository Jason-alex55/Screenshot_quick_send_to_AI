// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QList>
#include <QString>

namespace ai {

enum class SendMode { Inherit, Manual, Automatic };

struct Question
{
    QString prompt;
    QString providerId; // Empty follows the leftmost AI tab.
    SendMode mode = SendMode::Inherit;
};

struct QuickCommand
{
    QString id;
    QString name;
    Question question;
};

QList<QuickCommand> quickCommands();
void saveQuickCommands(const QList<QuickCommand>& commands);

// Capture the effective settings once, without changing global preferences.
Question resolveQuestion(Question question);

} // namespace ai
