// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ropestore.h"

#include "utils/confighandler.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>
#include <iterator>
#include <utility>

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
    // Same directory as the config ini (profile or portable folder).
    const QString dir =
      QFileInfo(ConfigHandler().configFilePath()).absolutePath();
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
    m_notesAvailable = loadNotes();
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

QString RopeStore::notesPath() const
{
    return QFileInfo(manifestPath()).dir().filePath(QStringLiteral("rope-notes.json"));
}

bool RopeStore::loadNotes()
{
    QFile file(notesPath());
    if (!file.exists()) {
        m_notes.clear();
        return true;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const auto doc = QJsonDocument::fromJson(file.readAll());
    const auto root = doc.object();
    if (file.error() != QFile::NoError || root.value("version").toInt() != 1 ||
        !root.value("notes").isArray()) {
        return false;
    }

    // Never replace an unreadable or partially understood file with an empty one.
    QList<RopeNote> notes;
    QSet<QString> ids;
    const auto entries = root.value("notes").toArray();
    for (const auto& value : entries) {
        const auto obj = value.toObject();
        RopeNote note;
        note.id = obj.value("id").toString();
        note.text = obj.value("text").toString();
        note.created = obj.value("created").toInteger();
        note.tilt = obj.value("tilt").toDouble();
        if (note.id.isEmpty() || ids.contains(note.id) ||
            note.text.trimmed().isEmpty() || note.created <= 0) {
            return false;
        }
        ids.insert(note.id);
        notes.append(note);
    }
    std::stable_sort(notes.begin(), notes.end(), [](const auto& a, const auto& b) {
        return a.created < b.created;
    });
    m_notes = std::move(notes);
    return true;
}

const RopeNote* RopeStore::findNote(const QString& id) const
{
    for (const auto& note : m_notes) {
        if (note.id == id) {
            return &note;
        }
    }
    return nullptr;
}

RopeNote RopeStore::newNote() const
{
    RopeNote note;
    note.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    note.created = QDateTime::currentMSecsSinceEpoch();
    note.tilt = randomTilt();
    return note;
}

bool RopeStore::saveNote(const RopeNote& note)
{
    if (note.id.isEmpty() || note.text.trimmed().isEmpty() || note.created <= 0) {
        return false;
    }
    if (!m_loaded) {
        reload();
    }
    if (!m_notesAvailable) {
        return false;
    }
    auto notes = m_notes;
    for (auto& item : notes) {
        if (item.id == note.id) {
            if (item.text == note.text) {
                return true;
            }
            item.text = note.text;
            return commitNotes(std::move(notes));
        }
    }
    // Reinstate an undone note at its original point in the time line.
    const auto pos = std::upper_bound(
      notes.begin(), notes.end(), note.created,
      [](qint64 created, const RopeNote& other) { return created < other.created; });
    notes.insert(pos, note);
    return commitNotes(std::move(notes));
}

bool RopeStore::removeNote(const QString& id)
{
    auto notes = m_notes;
    for (int i = 0; i < notes.size(); ++i) {
        if (notes.at(i).id == id) {
            notes.removeAt(i);
            return commitNotes(std::move(notes));
        }
    }
    return false;
}

bool RopeStore::commitNotes(QList<RopeNote> notes)
{
    if (!m_notesAvailable) {
        return false;
    }
    QJsonArray list;
    for (const auto& note : std::as_const(notes)) {
        list.append(QJsonObject{ { "id", note.id }, { "text", note.text },
                                 { "created", note.created }, { "tilt", note.tilt } });
    }
    const QJsonObject root{ { "version", 1 }, { "notes", list } };
    const auto bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    QSaveFile file(notesPath());
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
        !file.commit()) {
        return false;
    }
    // Publish only after the atomic replacement succeeded. A failed save leaves
    // the last committed card on the rope and the draft in its editor.
    m_notes = std::move(notes);
    notify();
    return true;
}

bool RopeStore::save(const QList<RopeShot>& shots) const
{
    QJsonArray list;
    for (const RopeShot& shot : shots) {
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

    const auto bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    QSaveFile file(manifestPath());
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() &&
           file.commit();
}

void RopeStore::notify()
{
    for (const Listener& listener : m_listeners) {
        if (listener) {
            listener();
        }
    }
}

RopeStore::RopeStore()
{
    // Serialize large PNG writes without occupying the OCR worker pool.
    m_writer.setMaxThreadCount(1);
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        // Finish writes explicitly requested before Quit. Publish the entries
        // while the GUI event loop and its image resources are still alive.
        m_quitting = true;
        m_writer.waitForDone();
        QCoreApplication::sendPostedEvents(this, QEvent::MetaCall);
    });
}

RopeShot RopeStore::makeShot(const QImage& image)
{
    if (!m_loaded) {
        reload();
    }
    RopeShot shot;
    shot.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QDir dir(saveDirectory());
    shot.created = qMax(QDateTime::currentMSecsSinceEpoch(), m_lastStamp + 1);
    do {
        const auto stamp = QDateTime::fromMSecsSinceEpoch(shot.created).toString(
          QStringLiteral("yyyyMMdd_HHmmss_zzz"));
        shot.path = dir.filePath(QStringLiteral("AIShot_%1.png").arg(stamp));
        if (!QFileInfo::exists(shot.path)) {
            break;
        }
        ++shot.created;
    } while (true);
    m_lastStamp = shot.created;
    shot.tilt = randomTilt();
    shot.sourceSize = image.size();
    return shot;
}

namespace {
bool writePng(const QString& path, const QImage& image)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && image.save(&file, "PNG") &&
           file.commit();
}

QPixmap makeThumbnail(const QImage& image, const QSize& bounds)
{
    if (image.isNull() || bounds.isEmpty()) {
        return {};
    }
    const auto scaled = bounds.width() < image.width() ||
                          bounds.height() < image.height()
                          ? image.scaled(bounds, Qt::KeepAspectRatio,
                                         Qt::SmoothTransformation)
                          : image;
    auto thumb = QPixmap::fromImage(scaled);
    thumb.setDevicePixelRatio(1);
    return thumb;
}
} // namespace

QString RopeStore::publishShot(const RopeShot& shot, const QImage& image)
{
    auto next = m_shots;
    next.append(shot);
    while (next.size() > maxShots()) {
        next.removeFirst();
    }
    if (!save(next)) {
        // This unique file was just created by this operation. The old
        // manifest is untouched, so retrying will not create duplicates.
        QFile::remove(shot.path);
        return {};
    }
    for (int i = 0; i < m_shots.size() + 1 - next.size(); ++i) {
        m_thumbs.remove(m_shots.at(i).id);
    }
    m_shots = std::move(next);
    // Build from the caller's pixels. No disk round trip or persistent
    // full-size QPixmap is needed for a freshly added shot.
    const auto bounds = thumbnailBounds();
    m_thumbs.insert(shot.id, { bounds, makeThumbnail(image, bounds) });
    notify();
    return shot.id;
}

QString RopeStore::addImage(const QImage& image)
{
    if (image.isNull()) {
        return {};
    }
    const auto shot = makeShot(image);
    return writePng(shot.path, image) ? publishShot(shot, image) : QString();
}

void RopeStore::addImageAsync(const QImage& image, Completion done)
{
    if (image.isNull() || m_quitting) {
        done({});
        return;
    }
    const auto shot = makeShot(image);
    m_writer.start([this, shot, image, done = std::move(done)] {
        const bool written = writePng(shot.path, image);
        QMetaObject::invokeMethod(this, [this, shot, written, image, done] {
            const auto id = written ? publishShot(shot, image) : QString();
            if (!m_quitting) {
                done(id);
            }
        }, Qt::QueuedConnection);
    });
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
        if (!writePng(shot.path, image)) {
            return false;
        }
        shot.sourceSize = image.size();
        const auto bounds = thumbnailBounds();
        m_thumbs.insert(id, { bounds, makeThumbnail(image, bounds) });
        const bool saved = save(m_shots);
        notify();
        return saved;
    }
    return false;
}

void RopeStore::remove(const QString& id, bool deleteFile)
{
    for (int i = 0; i < m_shots.size(); ++i) {
        if (m_shots.at(i).id != id) {
            continue;
        }
        auto next = m_shots;
        const auto shot = next.takeAt(i);
        if (!save(next)) {
            return;
        }
        m_shots = std::move(next);
        m_thumbs.remove(id);
        if (deleteFile) {
            // Trash, not unlink: taking a card off the rope is one click, so
            // the picture has to stay recoverable. Plain remove only when the
            // volume has no trash (network share, some FAT sticks).
            if (!QFile::moveToTrash(shot.path)) {
                QFile::remove(shot.path);
            }
        }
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
    const QSize bounds(maxWidth, maxHeight);
    const auto cached = m_thumbs.constFind(shot.id);
    if (cached != m_thumbs.cend() && cached->bounds == bounds) {
        return cached->pixels;
    }
    // Loading a QPixmap by path may also populate the global pixmap cache
    // with the full original. Decode into a temporary image instead.
    const auto thumb = makeThumbnail(QImage(shot.path), bounds);
    if (!thumb.isNull()) {
        m_thumbs.insert(shot.id, { bounds, thumb });
    }
    return thumb;
}
