// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

namespace translate {

// One downloadable file of a package component. `path` is relative to the
// models root (e.g. "runtime/ctranslate2.dll"); `url` is relative to the
// package base URL unless absolute.
struct PackageFile
{
    QString path;
    QString url;
    qint64 size{ 0 };            // bytes downloaded (possibly compressed)
    QString sha256;              // SHA-256 of the downloaded bytes
    QString encoding;            // "" = raw, "qcompress" = Qt qCompress stream
    qint64 installedSize{ 0 };   // bytes after decoding; 0 means same as size
    QString installedSha256;     // optional SHA-256 after decoding
};

struct PackageComponent
{
    QString id;
    QString name;
    QString description;
    QStringList depends;
    QVector<PackageFile> files;
    qint64 totalBytes() const;
};

// Downloads model components listed in <baseUrl>/manifest.json into the local
// models root, with SHA-256 verification and HTTP Range resume. All work runs
// on the thread that owns the store (the GUI thread for settings).
class ComponentStore : public QObject
{
    Q_OBJECT
public:
    enum class State
    {
        Missing,
        Queued,
        Downloading,
        Verifying,
        Installed,
        Error
    };
    Q_ENUM(State)

    explicit ComponentStore(QObject* parent = nullptr);
    ~ComponentStore() override;

    static ComponentStore* instance();

    // Base URL resolution: AISHOT_TRANSLATE_PACKAGES_URL, then the
    // translatePackagesUrl setting (defaults to the public ModelScope repo).
    // Empty when the source is explicitly disabled.
    QString baseUrl() const;
    QString manifestUrl() const;
    QString modelsRoot() const;

    bool manifestLoaded() const;
    bool manifestLoading() const;
    QString manifestError() const;
    QVector<PackageComponent> components() const;
    PackageComponent component(const QString& id) const;

    bool isInstalled(const QString& id) const;
    State state(const QString& id) const;
    qint64 received(const QString& id) const;
    qint64 total(const QString& id) const;
    QString error(const QString& id) const;

    // Fetches manifest.json (replaces the current component list).
    void reloadManifest();
    // Starts a download; required components are queued ahead of `id`.
    void download(const QString& id);
    // Stops a queued/downloading component. A .part file is kept for resume.
    void cancel(const QString& id);
    // Deletes the component's files from the models root (not while busy).
    void remove(const QString& id);

signals:
    void manifestChanged();
    void componentChanged(const QString& id);
    void componentFinished(const QString& id, bool ok, const QString& error);

private:
    static bool parseManifest(const QByteArray& body,
                              QVector<PackageComponent>* out,
                              QString* error);

    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace translate
