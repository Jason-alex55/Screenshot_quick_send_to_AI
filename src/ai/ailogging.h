// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QStandardPaths>
#include <QString>
#include <QTextStream>
#include <QUrl>
#include <QtGlobal>

// Single bounded diagnostic log for all AI / WebView2 modules.
//   Debug : high-frequency events (resize, show/hide, CDP retries). Dropped
//           in release builds unless AISHOT_AI_DEBUG=1 is set.
//   Info  : key lifecycle events, always recorded (needed for field diagnosis
//           of the blank-page issue).
//   Warn  : failures, always recorded.
// Paths and URLs must be reduced with safePath() / safeUrl() before logging so
// absolute paths, user names and query strings never land on disk.
// Header-only: CMake collects sources with GLOB_RECURSE at configure time, so
// adding a .cpp would require a full reconfigure.
namespace AiLog
{

enum class Level
{
    Debug,
    Info,
    Warn
};

inline bool verbose()
{
    static const bool enabled =
      qEnvironmentVariableIsSet("AISHOT_AI_DEBUG");
    return enabled;
}

inline QString logPath()
{
    static const QString path = []() {
        const QString base = QStandardPaths::writableLocation(
          QStandardPaths::AppLocalDataLocation);
        QDir().mkpath(base + QStringLiteral("/logs"));
        return base + QStringLiteral("/logs/webview.log");
    }();
    return path;
}

inline QString safePath(const QString& path)
{
    return QFileInfo(path).fileName();
}

inline QString safeUrl(const QString& url)
{
    return QUrl(url).host();
}

inline void write(Level level, const QString& message)
{
    if (level == Level::Debug && !verbose()) {
        return;
    }

    static QMutex mutex;
    QMutexLocker<QMutex> locker(&mutex);

    const QString path = logPath();
    // Keep at most ~1 MiB of diagnostics (current + one rotated backup).
    constexpr qint64 kMaxBytes = 512 * 1024;
    if (QFileInfo(path).size() > kMaxBytes) {
        const QString backup = path + QStringLiteral(".1");
        QFile::remove(backup);
        QFile::rename(path, backup);
    }

    QFile file(path);
    if (!file.open(QIODevice::Append | QIODevice::Text)) {
        return;
    }
    QTextStream out(&file);
    const char* tag = level == Level::Debug
                        ? "DBG"
                        : (level == Level::Info ? "INF" : "WRN");
    out << QDateTime::currentDateTime().toString(Qt::ISODate)
        << " [" << tag << "] " << message << "\n";
}

inline void debug(const QString& message)
{
    write(Level::Debug, message);
}

inline void info(const QString& message)
{
    write(Level::Info, message);
}

inline void warn(const QString& message)
{
    write(Level::Warn, message);
}

// Fixed failure codes only. Do not attach page responses or user input.
enum class Failure { Storage, Navigation, LoadTimeout, Attachment, Prompt, Submission };

inline void failure(Failure error)
{
    switch (error) {
        case Failure::Storage: warn(QStringLiteral("delivery.storage")); break;
        case Failure::Navigation: warn(QStringLiteral("delivery.navigation")); break;
        case Failure::LoadTimeout: warn(QStringLiteral("delivery.load_timeout")); break;
        case Failure::Attachment: warn(QStringLiteral("delivery.attachment")); break;
        case Failure::Prompt: warn(QStringLiteral("delivery.prompt")); break;
        case Failure::Submission: warn(QStringLiteral("delivery.submission")); break;
    }
}

} // namespace AiLog
