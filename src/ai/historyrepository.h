// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QString>
#include <QDateTime>

class QSqlDatabase;

// Persists API conversation text and thumbnail paths to a local SQLite
// database. Original screenshots are never stored.
class HistoryRepository
{
public:
    HistoryRepository();
    ~HistoryRepository();

    bool open();
    void close();

    // Start a new conversation, return its id.
    QString createConversation();

    // Append an assistant message to a conversation. Returns true on success.
    bool addMessage(const QString& conversationId,
                    const QString& role,
                    const QString& text);

    // Attach a thumbnail path (already written to disk) to a message.
    bool addThumbnail(const QString& conversationId,
                      const QString& thumbnailPath);

    // Delete conversations older than `days` days.
    int purgeOlderThan(int days);

    // Wipe all history.
    bool clearAll();

    static QString databasePath();
    static QString thumbnailsDirectory();

private:
    bool ensureSchema();
    QString m_dbPath;
};
