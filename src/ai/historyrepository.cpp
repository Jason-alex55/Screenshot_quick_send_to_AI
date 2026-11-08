// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "historyrepository.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QUuid>
#include <QVariant>

namespace {
constexpr auto kConnectionName = "aishot-history";
}

HistoryRepository::HistoryRepository()
  : m_dbPath(databasePath())
{}

HistoryRepository::~HistoryRepository()
{
    close();
}

QString HistoryRepository::databasePath()
{
    const QString base = QStandardPaths::writableLocation(
      QStandardPaths::AppLocalDataLocation);
    return base + QStringLiteral("/history/conversations.db");
}

QString HistoryRepository::thumbnailsDirectory()
{
    const QString base = QStandardPaths::writableLocation(
      QStandardPaths::AppLocalDataLocation);
    return base + QStringLiteral("/history/thumbnails");
}

bool HistoryRepository::open()
{
    if (QSqlDatabase::contains(kConnectionName)) {
        QSqlDatabase existing = QSqlDatabase::database(kConnectionName);
        return existing.isOpen() || existing.open();
    }
    QDir().mkpath(QFileInfo(m_dbPath).absolutePath());

    QSqlDatabase db = QSqlDatabase::addDatabase(
      QStringLiteral("QSQLITE"), QString::fromLatin1(kConnectionName));
    db.setDatabaseName(m_dbPath);
    if (!db.open()) {
        qWarning() << "AIShot: cannot open history db:"
                   << db.lastError().text();
        return false;
    }
    return ensureSchema();
}

void HistoryRepository::close()
{
    if (!QSqlDatabase::contains(kConnectionName)) {
        return;
    }
    // The QSqlDatabase handle must go out of scope before removeDatabase(),
    // otherwise Qt warns about a connection still in use.
    {
        QSqlDatabase db = QSqlDatabase::database(kConnectionName);
        if (db.isOpen()) {
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(kConnectionName);
}

bool HistoryRepository::ensureSchema()
{
    QSqlDatabase db = QSqlDatabase::database(kConnectionName);
    // Qt's SQLite driver executes ONE statement per exec(). Sending several
    // CREATE TABLEs joined by ';' silently fails and leaves a 0-byte db.
    const char* statements[] = {
      "CREATE TABLE IF NOT EXISTS conversations ("
      "  id TEXT PRIMARY KEY,"
      "  created_at INTEGER NOT NULL"
      ")",
      "CREATE TABLE IF NOT EXISTS messages ("
      "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "  conversation_id TEXT NOT NULL,"
      "  role TEXT NOT NULL,"
      "  content TEXT NOT NULL,"
      "  thumbnail_path TEXT,"
      "  created_at INTEGER NOT NULL,"
      "  FOREIGN KEY(conversation_id) REFERENCES conversations(id)"
      ")",
      "CREATE INDEX IF NOT EXISTS idx_messages_conversation "
      "  ON messages(conversation_id)",
      "CREATE INDEX IF NOT EXISTS idx_conversations_created "
      "  ON conversations(created_at)"
    };
    for (const char* sql : statements) {
        QSqlQuery query(db);
        if (!query.exec(QString::fromLatin1(sql))) {
            qWarning() << "AIShot: schema statement failed:"
                       << query.lastError().text();
            return false;
        }
    }
    return true;
}

QString HistoryRepository::createConversation()
{
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSqlQuery query(QSqlDatabase::database(kConnectionName));
    query.prepare(QStringLiteral(
      "INSERT INTO conversations (id, created_at) VALUES (:id, :ts)"));
    query.bindValue(QStringLiteral(":id"), id);
    query.bindValue(QStringLiteral(":ts"),
                    QDateTime::currentSecsSinceEpoch());
    query.exec();
    return id;
}

bool HistoryRepository::addMessage(const QString& conversationId,
                                   const QString& role,
                                   const QString& text)
{
    QSqlQuery query(QSqlDatabase::database(kConnectionName));
    query.prepare(QStringLiteral(
      "INSERT INTO messages (conversation_id, role, content, created_at) "
      "VALUES (:cid, :role, :content, :ts)"));
    query.bindValue(QStringLiteral(":cid"), conversationId);
    query.bindValue(QStringLiteral(":role"), role);
    query.bindValue(QStringLiteral(":content"), text);
    query.bindValue(QStringLiteral(":ts"),
                    QDateTime::currentSecsSinceEpoch());
    return query.exec();
}

bool HistoryRepository::addThumbnail(const QString& conversationId,
                                     const QString& thumbnailPath)
{
    QSqlQuery query(QSqlDatabase::database(kConnectionName));
    // ORDER BY / LIMIT on a bare UPDATE needs SQLITE_ENABLE_UPDATE_DELETE_LIMIT,
    // which Qt's SQLite plugin does not enable. Use a scalar subquery instead.
    query.prepare(QStringLiteral(
      "UPDATE messages SET thumbnail_path = :path "
      "WHERE id = (SELECT id FROM messages "
      "            WHERE conversation_id = :cid AND thumbnail_path IS NULL "
      "            ORDER BY id DESC LIMIT 1)"));
    query.bindValue(QStringLiteral(":path"), thumbnailPath);
    query.bindValue(QStringLiteral(":cid"), conversationId);
    return query.exec();
}

int HistoryRepository::purgeOlderThan(int days)
{
    const qint64 cutoff = QDateTime::currentSecsSinceEpoch() -
                          static_cast<qint64>(days) * 86400;
    QSqlDatabase db = QSqlDatabase::database(kConnectionName);
    if (!db.transaction()) {
        return -1;
    }

    // Foreign keys are OFF by default in SQLite, so deleting a conversation
    // used to leave all of its messages behind forever.
    QSqlQuery messages(db);
    messages.prepare(QStringLiteral(
      "DELETE FROM messages WHERE conversation_id IN "
      "(SELECT id FROM conversations WHERE created_at < :cutoff)"));
    messages.bindValue(QStringLiteral(":cutoff"), cutoff);
    if (!messages.exec()) {
        db.rollback();
        return -1;
    }

    QSqlQuery conversations(db);
    conversations.prepare(QStringLiteral(
      "DELETE FROM conversations WHERE created_at < :cutoff"));
    conversations.bindValue(QStringLiteral(":cutoff"), cutoff);
    if (!conversations.exec()) {
        db.rollback();
        return -1;
    }
    const int removed = conversations.numRowsAffected();
    if (!db.commit()) {
        return -1;
    }
    return removed;
}

bool HistoryRepository::clearAll()
{
    QSqlDatabase db = QSqlDatabase::database(kConnectionName);
    if (!db.transaction()) {
        return false;
    }
    QSqlQuery clearMessages(db);
    if (!clearMessages.exec(QStringLiteral("DELETE FROM messages"))) {
        db.rollback();
        return false;
    }
    QSqlQuery clearConversations(db);
    if (!clearConversations.exec(
          QStringLiteral("DELETE FROM conversations"))) {
        db.rollback();
        return false;
    }
    return db.commit();
}
