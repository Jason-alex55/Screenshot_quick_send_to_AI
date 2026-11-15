// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QHash>
#include <QImage>
#include <QList>
#include <QPixmap>
#include <QString>
#include <QRect>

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

// Manifest + picture folder for the rope.
//
// Layout:
//   <config dir>/rope.json                      - ordered list, newest last
//   <save directory>/AIShot_yyyyMMdd_HHmmss.png - the pictures themselves
//
// Newest-last matters: the row scrolls to its right end when a new picture
// lands, which is where the newest card is drawn.
class RopeStore
{
public:
    static RopeStore& instance();

    // Re-reads rope.json and drops entries whose file disappeared.
    void reload();

    const QList<RopeShot>& shots() const { return m_shots; }
    bool isEmpty() const { return m_shots.isEmpty(); }
    const RopeShot* find(const QString& id) const;

    // Where new pictures go. Falls back to <Pictures>/AIShot when the
    // configured directory is missing and cannot be created.
    QString saveDirectory() const;

    // Writes the picture to the save directory and appends a manifest entry.
    // Returns the new entry's id, or an empty string on failure.
    QString addImage(const QImage& image);

    // Overwrites the picture behind `id` (used after the user annotated it).
    bool replaceImage(const QString& id, const QImage& image);

    // Removes the entry. `deleteFile` also removes the picture from disk;
    // false keeps the file so an accidental delete is not data loss.
    void remove(const QString& id, bool deleteFile);

    // Cached downscale, at most `maxWidth` x `maxHeight`, aspect preserved.
    QPixmap thumbnail(const RopeShot& shot,
                      int maxWidth,
                      int maxHeight) const;

    // The rope shows at most this many cards; older entries stay on disk but
    // leave the manifest so the row cannot grow without bound.
    static int maxShots() { return 50; }

    using Listener = std::function<void()>;
    void addListener(Listener listener) { m_listeners.push_back(listener); }

private:
    RopeStore() = default;

    void notify();
    void save();
    QString manifestPath() const;
    void trimToLimit();

    QList<RopeShot> m_shots;
    mutable QHash<QString, QPixmap> m_thumbs;
    std::vector<Listener> m_listeners;
    bool m_loaded = false;
};
