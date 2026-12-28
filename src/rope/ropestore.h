// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QHash>
#include <QImage>
#include <QList>
#include <QPixmap>
#include <QString>
#include <QRect>
#include <QThreadPool>

#include <functional>
#include <vector>

// One picture hanging on the rope.
//
// The picture itself always lives on disk (the pictures on the rope are saved
// to a folder by default), so the manifest only carries the path plus the
// handful of values that make a card look like a real print: a random tilt,
// the original pixel size and when it was taken.
struct RopeShot
{
    QString id;
    QString path;
    qint64 created = 0; // msecs since epoch
    qreal tilt = 0.0;   // degrees, keeps the row from looking machine-made
    QSize sourceSize;   // original pixels, before thumbnail downscale

    bool fileExists() const;
};

// Text lives in a separate file. Old releases discard entries without a
// valid image path every time they rewrite rope.json.
struct RopeNote
{
    QString id;
    QString text;
    qint64 created = 0;
    qreal tilt = 0.0;
};

// Manifest + picture folder for the rope.
//
// Layout:
//   <config dir>/rope.json                      - ordered pictures, newest last
//   <config dir>/rope-notes.json                - text, timestamp and tilt
//   <save directory>/AIShot_yyyyMMdd_HHmmss.png - the pictures themselves
//
// Newest-last matters: the row scrolls to its right end when a new picture
// lands, which is where the newest card is drawn.
class RopeStore : public QObject
{
public:
    static RopeStore& instance();

    // Load both collections. Only pictures depend on an external file.
    void reload();

    const QList<RopeShot>& shots() const { return m_shots; }
    bool isEmpty() const { return m_shots.isEmpty() && m_notes.isEmpty(); }
    const RopeShot* find(const QString& id) const;

    const QList<RopeNote>& notes() const { return m_notes; }
    const RopeNote* findNote(const QString& id) const;
    RopeNote newNote() const;
    bool saveNote(const RopeNote& note);
    bool removeNote(const QString& id);
    bool notesAvailable() const { return m_notesAvailable; }

    // Where new pictures go. Falls back to <Pictures>/AIShot when the
    // configured directory is missing and cannot be created.
    QString saveDirectory() const;

    // Writes the picture to the save directory and appends a manifest entry.
    // Returns the new entry's id, or an empty string on failure.
    QString addImage(const QImage& image);
    using Completion = std::function<void(const QString&)>;
    // Called from the GUI thread. Completion runs there as well, unless the
    // application is exiting. Only the image writer touches the worker thread.
    void addImageAsync(const QImage& image, Completion done);
    static QSize thumbnailBounds() { return QSize(142, 98); }

    // Overwrites the picture behind `id` (used after the user annotated it).
    bool replaceImage(const QString& id, const QImage& image);

    // Removes the entry. `deleteFile` also removes the picture from disk;
    // false keeps the file so an accidental delete is not data loss.
    void remove(const QString& id, bool deleteFile);

    // Cached downscale, at most `maxWidth` x `maxHeight`, aspect preserved.
    QPixmap thumbnail(const RopeShot& shot,
                      int maxWidth,
                      int maxHeight) const;

    // The rope shows at most this many pictures; older entries stay on disk but
    // leave the manifest so the row cannot grow without bound.
    static int maxShots() { return 50; }

    using Listener = std::function<void()>;
    void addListener(Listener listener) { m_listeners.push_back(listener); }

private:
    RopeStore();

    void notify();
    bool save(const QList<RopeShot>& shots) const;
    QString manifestPath() const;
    RopeShot makeShot(const QImage& image);
    QString publishShot(const RopeShot& shot, const QImage& image);

    QString notesPath() const;
    bool loadNotes();
    bool commitNotes(QList<RopeNote> notes);

    QList<RopeNote> m_notes;
    bool m_notesAvailable = true;
    QList<RopeShot> m_shots;
    struct Thumbnail
    {
        QSize bounds;
        QPixmap pixels;
    };
    mutable QHash<QString, Thumbnail> m_thumbs;
    QThreadPool m_writer;
    qint64 m_lastStamp = 0;
    bool m_quitting = false;
    std::vector<Listener> m_listeners;
    bool m_loaded = false;
};
