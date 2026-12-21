// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "modelruntime.h"

#include "utils/confighandler.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace translate {

QString defaultModelsRoot()
{
    return QDir(
             QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
      .filePath(QStringLiteral("models"));
}

QString modelsRootDir()
{
    const QByteArray env = qgetenv("AISHOT_MODELS_DIR");
    if (!env.isEmpty()) {
        return QString::fromLocal8Bit(env);
    }
    QString configured;
    // AIShot's app name / org are set before any engine touches this; guard
    // anyway because the delay-load hook can run while a worker thread asks
    // for the runtime path.
    if (QCoreApplication::instance() != nullptr) {
        configured = ConfigHandler().translateModelsDir().trimmed();
    }
    if (!configured.isEmpty()) {
        return configured;
    }
    return defaultModelsRoot();
}

QString runtimeDir(const QString& modelsRoot)
{
    const QString root =
      modelsRoot.trimmed().isEmpty() ? modelsRootDir() : modelsRoot.trimmed();
    return QDir(root).filePath(QStringLiteral("runtime"));
}

QString runtimeLibraryPath(const QString& fileName, const QString& modelsRoot)
{
    return QDir(runtimeDir(modelsRoot)).filePath(fileName);
}

bool localRuntimeInstalled(const QString& modelsRoot)
{
    const QString dir = runtimeDir(modelsRoot);
    if (QFileInfo::exists(QDir(dir).filePath(QStringLiteral("ctranslate2.dll"))) &&
        QFileInfo::exists(QDir(dir).filePath(QStringLiteral("libiomp5md.dll")))) {
        return true;
    }
    if (QCoreApplication::instance() == nullptr) {
        return false;
    }
    const QString appDir = QCoreApplication::applicationDirPath();
    return QFileInfo::exists(
             QDir(appDir).filePath(QStringLiteral("ctranslate2.dll"))) &&
           QFileInfo::exists(
             QDir(appDir).filePath(QStringLiteral("libiomp5md.dll")));
}

} // namespace translate
