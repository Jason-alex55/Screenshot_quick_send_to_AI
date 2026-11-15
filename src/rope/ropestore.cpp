// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ropestore.h"

#include "utils/confighandler.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>
#include <iterator>

namespace {
constexpr const char* kManifestName = "rope.json";
constexpr const char* kSavePathKey = "ropeSavePath";

// Cards look hand-hung rather than printed by a machine: every entry gets a
// small permanent tilt. Kept small on purpose - more than ~4 degrees makes the
// row look broken instead of casual.
qreal randomTilt()
{
    const qreal span = 3.5;
    const qreal unit =
      QRandomGenerator::global()->generateDouble() * 2.0 - 1.0;
    return unit * span;
}
} // namespace

bool RopeShot::fileExists() const
{
    return !path.isEmpty() && QFileInfo::exists(path);
}

RopeStore& RopeStore::instance()
{
    static RopeStore store;
    return store;
}

QString RopeStore::manifestPath() const
{
    const QSettings probe(QSettings::IniFormat,
                          QSettings::UserScope,
                          QCoreApplication::organizationName(),
                          QCoreApplication::applicationName());
    const QString dir = QFileInfo(probe.fileName()).absolutePath();
    QDir().mkpath(dir);
    return QDir(dir).filePath(QString::fromLatin1(kManifestName));
}

QString RopeStore::saveDirectory() const
{
    QString configured =
      ConfigHandler().value(QString::fromLatin1(kSavePathKey)).toString();
    configured = configured.trimmed();
    if (configured.isEmpty()) {
        configured = QDir(QStandardPaths::writableLocation(
                            QStandardPaths::PicturesLocation))
                       .filePath(QStringLiteral("AIShot"));
    }
    QDir dir(configured);
    if (!dir.exists() && !QDir().mkpath(configured)) {
        const QString fallback =
          QDir(QStandardPaths::writableLocation(
                 QStandardPaths::PicturesLocation))
            .filePath(QStringLiteral("AIShot"));
        if (QDir().mkpath(fallback)) {
            return fallback;
        }
    }
    return QDir::cleanPath(configured);
}

void RopeStore::reload()
{
    m_loaded = true;
    m_shots.clear();
    m_thumbs.clear();

    QFile file(manifestPath());
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    file.close();
    if (!doc.isObject()) {
        return;
    }
    const QJsonArray list = doc.object().value(QStringLiteral("shots")).toArray();
    for (const QJsonValue& value : list) {
        if (!value.isObject()) {
            continue;
        }
        const QJsonObject obj = value.toObject();
        RopeShot shot;
        shot.id = obj.value(QStringLiteral("id")).toString();
        shot.path = obj.value(QStringLiteral("path")).toString();
        shot.created = static_cast<qint64>(
          obj.value(QStringLiteral("created")).toDouble());
        shot.tilt = obj.value(QStringLiteral("tilt")).toDouble();
        shot.sourceSize =
          QSize(obj.value(QStringLiteral("w")).toInt(),
                obj.value(QStringLiteral("h")).toInt());
        if (shot.id.isEmpty() || !shot.fileExists()) {
            continue;
        }
        m_shots.append(shot);
    }
    std::sort(m_shots.begin(), m_shots.end(), [](const RopeShot& a, const RopeShot& b) {
        return a.created < b.created;
    });
}

void RopeStore::save()
{
    QJsonArray list;
    for (const RopeShot& shot : m_shots) {
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), shot.id);
        obj.insert(QStringLiteral("path"), shot.path);
        obj.insert(QStringLiteral("created"),
                   static_cast<double>(shot.created));
        obj.insert(QStringLiteral("tilt"), shot.tilt);
        obj.insert(QStringLiteral("w"), shot.sourceSize.width());
        obj.insert(QStringLiteral("h"), shot.sourceSize.height());
        list.append(obj);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("shots"), list);

    const QString path = manifestPath();
    // Write to a sibling then rename: a killed process must never leave a
    // half-written manifest behind, that would lose every card at once.
    const QString temp = path + QStringLiteral(".tmp");
    QFile file(temp);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    file.flush();
    file.close();
    QFile::remove(path);
    QFile::rename(temp, path);
}

void RopeStore::notify()
{
    for (const Listener& listener : m_listeners) {
        if (listener) {
            listener();
        }
    }
}

void RopeStore::trimToLimit()
{
    // Oldest first, so dropping from the front keeps the newest cards.
    while (m_shots.size() > maxShots()) {
        const RopeShot oldest = m_shots.takeFirst();
        m_thumbs.remove(oldest.id);
    }
}

QString RopeStore::addImage(const QImage& image)
{
    if (image.isNull()) {
        return QString();
    }
    if (!m_loaded) {
        reload();
    }
    const QString dir = saveDirectory();
    if (!QDir().mkpath(dir)) {
        return QString();
    }
    const QString stamp =
      QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"));
    const QString fileName = QStringLiteral("AIShot_%1.png").arg(stamp);
    const QString path = QDir(dir).filePath(fileName);
    if (!image.save(path, "PNG")) {
        return QString();
    }

    RopeShot shot;
    shot.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    shot.path = path;
    shot.created = QDateTime::currentMSecsSinceEpoch();
    shot.tilt = randomTilt();
    shot.sourceSize = image.size();
    m_shots.append(shot);
    trimToLimit();
    save();
    m_thumbs.insert(shot.id, QPixmap::fromImage(image));
    notify();
    return shot.id;
}

bool RopeStore::replaceImage(const QString& id, const QImage& image)
{
    if (image.isNull()) {
        return false;
    }
    for (RopeShot& shot : m_shots) {
        if (shot.id != id) {
            continue;
        }
        if (!image.save(shot.path, "PNG")) {
            return false;
        }
        shot.sourceSize = image.size();
        m_thumbs.remove(id);
        save();
        notify();
        return true;
    }
    return false;
}

void RopeStore::remove(const QString& id, bool deleteFile)
{
    for (int i = 0; i < m_shots.size(); ++i) {
        if (m_shots.at(i).id != id) {
            continue;
        }
        const RopeShot shot = m_shots.takeAt(i);
        m_thumbs.remove(id);
        if (deleteFile) {
            // Trash, not unlink: taking a card off the rope is one click, so
            // the picture has to stay recoverable. Plain remove only when the
            // volume has no trash (network share, some FAT sticks).
            if (!QFile::moveToTrash(shot.path)) {
                QFile::remove(shot.path);
            }
        }
        save();
        notify();
        return;
    }
}

const RopeShot* RopeStore::find(const QString& id) const
{
    for (const RopeShot& shot : m_shots) {
        if (shot.id == id) {
            return &shot;
        }
    }
    return nullptr;
}

QPixmap RopeStore::thumbnail(const RopeShot& shot,
                             int maxWidth,
                             int maxHeight) const
{
    const QString key =
      QStringLiteral("%1@%2x%3").arg(shot.id).arg(maxWidth).arg(maxHeight);
    const auto cached = m_thumbs.constFind(key);
    if (cached != m_thumbs.constEnd()) {
        return cached.value();
    }
    QPixmap source(shot.path);
    if (source.isNull()) {
        return QPixmap();
    }
    // Only ever shrink: a small source stays crisp instead of being blown up
    // and then drawn blurry on the card.
    if (source.width() > maxWidth || source.height() > maxHeight) {
        source = source.scaled(maxWidth,
                               maxHeight,
                               Qt::KeepAspectRatio,
                               Qt::SmoothTransformation);
    }
    for (auto it = m_thumbs.begin(); it != m_thumbs.end();) {
        // One cached size per shot is enough; drop the previous scale.
        it = it.key().startsWith(shot.id + QLatin1Char('@')) &&
                 it.key() != key
               ? m_thumbs.erase(it)
               : std::next(it);
    }
    m_thumbs.insert(key, source);
    return source;
}
