// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "componentstore.h"

#include "ai/ailogging.h"
#include "modelruntime.h"
#include "utils/confighandler.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <functional>

namespace translate {

qint64 PackageComponent::totalBytes() const
{
    qint64 sum = 0;
    for (const PackageFile& file : files) {
        sum += qMax<qint64>(0, file.size);
    }
    return sum;
}

namespace {

constexpr int kManifestTimeoutMs = 8000;
constexpr int kFileTimeoutMs = 60000;
constexpr qint64 kMaxManifestBytes = 2 * 1024 * 1024;

QString hashFile(const QString& path, bool* ok)
{
    *ok = false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    char buffer[256 * 1024];
    while (true) {
        const qint64 n = file.read(buffer, sizeof(buffer));
        if (n < 0) {
            return QString();
        }
        if (n == 0) {
            break;
        }
        hash.addData(QByteArrayView(buffer, qsizetype(n)));
    }
    *ok = true;
    return QString::fromLatin1(hash.result().toHex());
}

qint64 installedSizeOf(const PackageFile& f)
{
    return f.installedSize > 0 ? f.installedSize : f.size;
}

bool safeRelativePath(const QString& path)
{
    if (path.isEmpty() || QDir::isAbsolutePath(path) || path.startsWith('/') ||
        path.startsWith('\\')) {
        return false;
    }
    const QString clean = QDir::cleanPath(path);
    return clean != QStringLiteral("..") &&
           !clean.startsWith(QStringLiteral("../")) &&
           !clean.contains(QStringLiteral("/../"));
}

} // namespace

struct ComponentStore::Impl
{
    ComponentStore* q{ nullptr };
    QNetworkAccessManager* nam{ nullptr };
    QNetworkReply* manifestReply{ nullptr };
    QVector<PackageComponent> components;
    bool manifestLoaded{ false };
    bool manifestLoading{ false };
    QString manifestError;

    // Active download state (one component, one file at a time).
    QString activeId;
    int fileIndex{ 0 };
    qint64 doneBytes{ 0 };
    qint64 fileReceived{ 0 };
    qint64 fileResumeAt{ 0 };
    bool cancelRequested{ false };
    bool verifying{ false };
    QFile partFile;
    QNetworkReply* fileReply{ nullptr };

    QStringList queue;
    QHash<QString, QString> errors;

    PackageComponent find(const QString& id) const
    {
        for (const PackageComponent& c : components) {
            if (c.id == id) {
                return c;
            }
        }
        return PackageComponent();
    }

    bool installed(const PackageComponent& c) const
    {
        if (c.id.isEmpty() || c.files.isEmpty()) {
            return false;
        }
        const QString root = q->modelsRoot();
        for (const PackageFile& f : c.files) {
            const QFileInfo info(QDir(root).filePath(f.path));
            if (!info.exists() || !info.isFile()) {
                return false;
            }
            if (installedSizeOf(f) > 0 && info.size() != installedSizeOf(f)) {
                return false;
            }
        }
        return true;
    }

    bool requiresMissing(const PackageComponent& c) const
    {
        for (const QString& req : c.depends) {
            const PackageComponent r = find(req);
            if (!r.id.isEmpty() && !installed(r)) {
                return true;
            }
        }
        return false;
    }

    QString resolveUrl(const QString& base, const QString& url) const
    {
        const QUrl u(url);
        if (!u.isRelative()) {
            return u.toString();
        }
        return QUrl(base).resolved(url).toString();
    }

    void closePart()
    {
        if (partFile.isOpen()) {
            partFile.flush();
            partFile.close();
        }
    }

    void resetRun()
    {
        activeId.clear();
        fileIndex = 0;
        doneBytes = 0;
        fileReceived = 0;
        fileResumeAt = 0;
        cancelRequested = false;
        verifying = false;
        closePart();
        if (fileReply != nullptr) {
            fileReply->deleteLater();
            fileReply = nullptr;
        }
    }

    void failActive(const QString& message)
    {
        const QString id = activeId;
        if (id.isEmpty()) {
            return;
        }
        if (fileReply != nullptr) {
            QNetworkReply* reply = fileReply;
            fileReply = nullptr;
            reply->abort();
            reply->deleteLater();
        }
        resetRun();
        const QStringList dropped = queue;
        queue.clear();
        if (!id.isEmpty()) {
            errors.insert(id, message);
        }
        AiLog::warn(QStringLiteral("components: %1 download failed: %2")
                      .arg(id, message));
        Q_EMIT q->componentChanged(id);
        Q_EMIT q->componentFinished(id, false, message);
        for (const QString& droppedId : dropped) {
            Q_EMIT q->componentChanged(droppedId);
        }
    }

    void startNextFile();
    void pump();

    void startComponent(const PackageComponent& c)
    {
        activeId = c.id;
        fileIndex = 0;
        doneBytes = 0;
        fileReceived = 0;
        fileResumeAt = 0;
        cancelRequested = false;
        verifying = false;
        errors.remove(c.id);
        Q_EMIT q->componentChanged(c.id);
        startNextFile();
    }
};

void ComponentStore::Impl::startNextFile()
{
    const PackageComponent c = find(activeId);
    if (c.id.isEmpty() || fileIndex >= c.files.size()) {
        const QString doneId = activeId;
        resetRun();
        AiLog::info(QStringLiteral("components: %1 installed").arg(doneId));
        Q_EMIT q->componentChanged(doneId);
        Q_EMIT q->componentFinished(doneId, true, QString());
        pump();
        return;
    }

    const PackageFile f = c.files.at(fileIndex);
    const QString root = q->modelsRoot();
    const QString target = QDir(root).filePath(f.path);
    const QFileInfo targetInfo(target);
    // Trust an existing final file when its size matches the manifest; this
    // lets a component whose remaining dependency was missing finish quickly.
    if (targetInfo.exists() && targetInfo.isFile() &&
        (installedSizeOf(f) <= 0 || targetInfo.size() == installedSizeOf(f))) {
        doneBytes += qMax<qint64>(0, f.size);
        fileReceived = 0;
        fileResumeAt = 0;
        ++fileIndex;
        startNextFile();
        return;
    }

    QDir().mkpath(QFileInfo(target).absolutePath());
    const QString part = target + QStringLiteral(".part");
    qint64 existing = QFileInfo(part).size();
    if (f.size > 0 && existing > f.size) {
        QFile::remove(part);
        existing = 0;
    }
    closePart();
    partFile.setFileName(part);
    QIODevice::OpenMode mode = QIODevice::WriteOnly;
    mode |= existing > 0 ? QIODevice::Append : QIODevice::Truncate;
    if (!partFile.open(mode)) {
        failActive(tr("无法写入 %1").arg(QDir::toNativeSeparators(part)));
        return;
    }
    fileReceived = existing;
    fileResumeAt = existing;

    const QString base = q->baseUrl();
    QNetworkRequest req(QUrl(resolveUrl(base, f.url)));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(kFileTimeoutMs);
    if (existing > 0) {
        req.setRawHeader("Range",
                         QByteArrayLiteral("bytes=") +
                           QByteArray::number(existing) + '-');
    }
    const QString id = activeId;
    QNetworkReply* reply = nam->get(req);
    fileReply = reply;

    QObject::connect(reply, &QNetworkReply::readyRead, q, [this, reply, id, f, part]() {
        if (activeId != id || fileReply != reply || cancelRequested) {
            return;
        }
        // A server that ignores Range answers 200 with the whole file; drop
        // the stale partial prefix instead of appending a duplicate copy.
        if (fileResumeAt > 0) {
            const int status =
              reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (status == 200) {
                closePart();
                partFile.open(QIODevice::WriteOnly | QIODevice::Truncate);
                fileReceived = 0;
                fileResumeAt = 0;
            }
        }
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty()) {
            return;
        }
        if (partFile.write(chunk) != chunk.size()) {
            fileReply = nullptr;
            reply->abort();
            reply->deleteLater();
            failActive(tr("写入 %1 失败").arg(QDir::toNativeSeparators(part)));
            return;
        }
        fileReceived += chunk.size();
        if (f.size > 0 && fileReceived > f.size) {
            fileReply = nullptr;
            reply->abort();
            reply->deleteLater();
            QFile::remove(part);
            failActive(tr("下载的数据超过声明大小"));
            return;
        }
        Q_EMIT q->componentChanged(id);
    });

    QObject::connect(reply, &QNetworkReply::finished, q, [this, reply, id, target, f]() {
        if (fileReply != reply) {
            reply->deleteLater();
            return;
        }
        fileReply = nullptr;
        const bool cancelled = cancelRequested;
        const int status =
          reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QNetworkReply::NetworkError netError = reply->error();
        const QString netErrorText = reply->errorString();
        const QByteArray tail = reply->readAll();
        reply->deleteLater();
        if (activeId != id) {
            return;
        }
        if (cancelled) {
            closePart();
            resetRun();
            Q_EMIT q->componentChanged(id);
            pump();
            return;
        }
        if (status == 416) {
            closePart();
            QFile::remove(target + QStringLiteral(".part"));
            failActive(tr("续传位置已失效，请重试"));
            return;
        }
        if (netError != QNetworkReply::NoError) {
            closePart();
            failActive(tr("下载失败：%1").arg(netErrorText));
            return;
        }
        if (status != 0 && status != 200 && status != 206) {
            closePart();
            failActive(tr("下载失败：HTTP %1").arg(status));
            return;
        }
        if (!tail.isEmpty()) {
            if (fileResumeAt > 0 && status == 200) {
                closePart();
                partFile.open(QIODevice::WriteOnly | QIODevice::Truncate);
                fileReceived = 0;
                fileResumeAt = 0;
            }
            if (!partFile.isOpen() ||
                partFile.write(tail) != tail.size()) {
                closePart();
                failActive(tr("写入下载文件失败"));
                return;
            }
            fileReceived += tail.size();
        }
        closePart();
        if (f.size > 0 && fileReceived != f.size) {
            QFile::remove(target + QStringLiteral(".part"));
            failActive(tr("文件大小不匹配（期望 %1 字节，实际 %2 字节）")
                         .arg(f.size)
                         .arg(fileReceived));
            return;
        }

        verifying = true;
        Q_EMIT q->componentChanged(id);
        bool hashOk = false;
        const QString digest = hashFile(target + QStringLiteral(".part"), &hashOk);
        verifying = false;
        if (!hashOk) {
            failActive(tr("无法读取下载完成的文件进行校验"));
            return;
        }
        if (!f.sha256.isEmpty() &&
            digest.compare(f.sha256.trimmed(), Qt::CaseInsensitive) != 0) {
            QFile::remove(target + QStringLiteral(".part"));
            failActive(tr("SHA-256 校验失败，下载的文件已删除"));
            return;
        }
        const QString partPath = target + QStringLiteral(".part");
        QString readyPath = partPath;
        if (f.encoding == QStringLiteral("qcompress")) {
            verifying = true;
            Q_EMIT q->componentChanged(id);
            QFile packed(partPath);
            if (!packed.open(QIODevice::ReadOnly)) {
                verifying = false;
                failActive(tr("无法读取下载完成的文件进行解压"));
                return;
            }
            const QByteArray compressed = packed.readAll();
            packed.close();
            const QByteArray decoded = qUncompress(compressed);
            const qint64 wantedSize = installedSizeOf(f);
            if (decoded.isEmpty() ||
                (wantedSize > 0 && decoded.size() != wantedSize)) {
                verifying = false;
                QFile::remove(partPath);
                failActive(tr("解压失败（解压后大小与清单不一致）"));
                return;
            }
            if (!f.installedSha256.isEmpty()) {
                QCryptographicHash hash(QCryptographicHash::Sha256);
                hash.addData(decoded);
                if (QString::fromLatin1(hash.result().toHex())
                      .compare(f.installedSha256.trimmed(), Qt::CaseInsensitive) != 0) {
                    verifying = false;
                    QFile::remove(partPath);
                    failActive(tr("解压后的文件 SHA-256 校验失败"));
                    return;
                }
            }
            const QString unpackPath = target + QStringLiteral(".unpack");
            QFile unpacked(unpackPath);
            if (!unpacked.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
                unpacked.write(decoded) != decoded.size()) {
                verifying = false;
                QFile::remove(unpackPath);
                failActive(tr("无法写入解压后的文件：%1")
                             .arg(QDir::toNativeSeparators(target)));
                return;
            }
            unpacked.close();
            QFile::remove(partPath);
            readyPath = unpackPath;
        }
        verifying = false;
        if (QFileInfo::exists(target) && !QFile::remove(target)) {
            QFile::remove(readyPath);
            failActive(tr("无法替换已有文件：%1")
                         .arg(QDir::toNativeSeparators(target)));
            return;
        }
        if (!QFile::rename(readyPath, target)) {
            QFile::remove(readyPath);
            failActive(tr("无法保存文件：%1")
                         .arg(QDir::toNativeSeparators(target)));
            return;
        }
        doneBytes += qMax<qint64>(0, f.size);
        fileReceived = 0;
        fileResumeAt = 0;
        ++fileIndex;
        Q_EMIT q->componentChanged(id);
        startNextFile();
    });
}

void ComponentStore::Impl::pump()
{
    if (!activeId.isEmpty()) {
        return;
    }
    while (!queue.isEmpty()) {
        const QString id = queue.takeFirst();
        const PackageComponent c = find(id);
        if (c.id.isEmpty()) {
            continue;
        }
        if (installed(c) && !requiresMissing(c)) {
            Q_EMIT q->componentChanged(id);
            Q_EMIT q->componentFinished(id, true, QString());
            continue;
        }
        startComponent(c);
        return;
    }
}

ComponentStore::ComponentStore(QObject* parent)
  : QObject(parent)
  , d(std::make_unique<Impl>())
{
    d->q = this;
    d->nam = new QNetworkAccessManager(this);
}

ComponentStore::~ComponentStore() = default;

ComponentStore* ComponentStore::instance()
{
    static ComponentStore* store = new ComponentStore();
    return store;
}

bool ComponentStore::parseManifest(const QByteArray& body,
                                   QVector<PackageComponent>* out,
                                   QString* error)
{
    if (body.size() > kMaxManifestBytes) {
        *error = tr("组件清单过大");
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        *error = tr("组件清单不是有效的 JSON：%1").arg(parseError.errorString());
        return false;
    }
    const QJsonArray array = doc.object().value(QStringLiteral("components")).toArray();
    QVector<PackageComponent> list;
    for (const QJsonValue& value : array) {
        const QJsonObject obj = value.toObject();
        PackageComponent c;
        c.id = obj.value(QStringLiteral("id")).toString().trimmed();
        if (c.id.isEmpty()) {
            continue;
        }
        for (const PackageComponent& existing : list) {
            if (existing.id == c.id) {
                *error = tr("组件清单里有重复的 id：%1").arg(c.id);
                return false;
            }
        }
        c.name = obj.value(QStringLiteral("name")).toString(c.id);
        c.description = obj.value(QStringLiteral("description")).toString();
        for (const QJsonValue& req : obj.value(QStringLiteral("requires")).toArray()) {
            const QString id = req.toString().trimmed();
            if (!id.isEmpty()) {
                c.depends.append(id);
            }
        }
        for (const QJsonValue& fv : obj.value(QStringLiteral("files")).toArray()) {
            const QJsonObject fo = fv.toObject();
            PackageFile f;
            f.path = fo.value(QStringLiteral("path")).toString();
            f.url = fo.value(QStringLiteral("url")).toString();
            f.size = qint64(fo.value(QStringLiteral("size")).toDouble(0));
            f.sha256 = fo.value(QStringLiteral("sha256")).toString();
            f.encoding = fo.value(QStringLiteral("encoding")).toString().trimmed().toLower();
            f.installedSize =
              qint64(fo.value(QStringLiteral("installedSize")).toDouble(0));
            f.installedSha256 =
              fo.value(QStringLiteral("installedSha256")).toString();
            if (!safeRelativePath(f.path) || f.url.isEmpty()) {
                *error = tr("组件 %1 的文件路径不合法：%2").arg(c.id, f.path);
                return false;
            }
            c.files.append(f);
        }
        if (c.files.isEmpty()) {
            continue;
        }
        list.append(c);
    }
    if (list.isEmpty()) {
        *error = tr("组件清单里没有任何可用组件");
        return false;
    }
    for (const PackageComponent& c : list) {
        for (const QString& req : c.depends) {
            bool found = false;
            for (const PackageComponent& other : list) {
                if (other.id == req) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                *error = tr("组件 %1 依赖了不存在的组件 %2").arg(c.id, req);
                return false;
            }
        }
    }
    *out = list;
    return true;
}

QString ComponentStore::baseUrl() const
{
    QString base = qEnvironmentVariable("AISHOT_TRANSLATE_PACKAGES_URL").trimmed();
    if (base.isEmpty() && QCoreApplication::instance() != nullptr) {
        base = ConfigHandler().translatePackagesUrl().trimmed();
    }
    if (base.isEmpty()) {
        return QString();
    }
    if (!base.endsWith('/') &&
        !base.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive)) {
        base += '/';
    }
    return base;
}

QString ComponentStore::manifestUrl() const
{
    const QString base = baseUrl();
    if (base.isEmpty()) {
        return QString();
    }
    if (base.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive)) {
        return base;
    }
    return QUrl(base).resolved(QStringLiteral("manifest.json")).toString();
}

QString ComponentStore::modelsRoot() const
{
    return modelsRootDir();
}

bool ComponentStore::manifestLoaded() const
{
    return d->manifestLoaded;
}

bool ComponentStore::manifestLoading() const
{
    return d->manifestLoading;
}

QString ComponentStore::manifestError() const
{
    return d->manifestError;
}

QVector<PackageComponent> ComponentStore::components() const
{
    return d->components;
}

PackageComponent ComponentStore::component(const QString& id) const
{
    return d->find(id);
}

bool ComponentStore::isInstalled(const QString& id) const
{
    return d->installed(d->find(id));
}

ComponentStore::State ComponentStore::state(const QString& id) const
{
    if (id.isEmpty()) {
        return State::Missing;
    }
    if (d->activeId == id) {
        return d->verifying ? State::Verifying : State::Downloading;
    }
    if (d->queue.contains(id)) {
        return State::Queued;
    }
    if (isInstalled(id)) {
        return State::Installed;
    }
    if (d->errors.contains(id)) {
        return State::Error;
    }
    return State::Missing;
}

qint64 ComponentStore::received(const QString& id) const
{
    if (d->activeId == id) {
        return d->doneBytes + d->fileReceived;
    }
    if (isInstalled(id)) {
        return total(id);
    }
    return 0;
}

qint64 ComponentStore::total(const QString& id) const
{
    return d->find(id).totalBytes();
}

QString ComponentStore::error(const QString& id) const
{
    return d->errors.value(id);
}

void ComponentStore::reloadManifest()
{
    // Keep the current list/active transfer intact while something is
    // downloading: the active component lookup relies on the same list.
    if (d->manifestLoading || !d->activeId.isEmpty()) {
        return;
    }
    if (d->manifestReply != nullptr) {
        d->manifestReply->disconnect();
        d->manifestReply->abort();
        d->manifestReply->deleteLater();
        d->manifestReply = nullptr;
    }
    d->manifestLoading = true;
    d->manifestLoaded = false;
    d->manifestError.clear();
    d->components.clear();
    d->errors.clear();
    Q_EMIT manifestChanged();

    const QString url = manifestUrl();
    if (url.isEmpty()) {
        d->manifestLoading = false;
        d->manifestError =
          tr("未配置组件下载地址（可在设置文件里设置 translatePackagesUrl，"
             "或设置环境变量 AISHOT_TRANSLATE_PACKAGES_URL）");
        Q_EMIT manifestChanged();
        return;
    }
    QNetworkRequest req{ QUrl(url) };
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(kManifestTimeoutMs);
    QNetworkReply* reply = d->nam->get(req);
    d->manifestReply = reply;
    QObject::connect(reply, &QNetworkReply::finished, this, [this, reply, url]() {
        if (d->manifestReply != reply) {
            reply->deleteLater();
            return;
        }
        d->manifestReply = nullptr;
        d->manifestLoading = false;
        const int status =
          reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QNetworkReply::NetworkError netError = reply->error();
        const QString netErrorText = reply->errorString();
        const QByteArray body = reply->readAll();
        reply->deleteLater();
        if (netError != QNetworkReply::NoError || (status != 0 && status != 200)) {
            d->manifestError =
              netError != QNetworkReply::NoError
                ? tr("无法获取组件列表：%1").arg(netErrorText)
                : tr("无法获取组件列表：HTTP %1").arg(status);
            AiLog::warn(QStringLiteral("components: manifest %1 failed: %2")
                          .arg(url, d->manifestError));
            Q_EMIT manifestChanged();
            return;
        }
        QVector<PackageComponent> list;
        QString error;
        if (!parseManifest(body, &list, &error)) {
            d->manifestError = error;
            AiLog::warn(QStringLiteral("components: bad manifest: %1").arg(error));
            Q_EMIT manifestChanged();
            return;
        }
        d->components = list;
        d->manifestLoaded = true;
        AiLog::info(QStringLiteral("components: manifest loaded (%1 components)")
                      .arg(list.size()));
        Q_EMIT manifestChanged();
    });
}

void ComponentStore::download(const QString& id)
{
    const PackageComponent comp = d->find(id);
    if (comp.id.isEmpty()) {
        return;
    }
    if (d->activeId == id || d->queue.contains(id)) {
        return;
    }
    QStringList chain;
    std::function<void(const PackageComponent&)> collect =
      [&](const PackageComponent& c) {
          for (const QString& req : c.depends) {
              const PackageComponent rc = d->find(req);
              if (!rc.id.isEmpty()) {
                  collect(rc);
              }
          }
          if ((!d->installed(c) || d->requiresMissing(c)) && !chain.contains(c.id)) {
              chain.append(c.id);
          }
      };
    collect(comp);
    if (chain.isEmpty()) {
        Q_EMIT componentFinished(id, true, QString());
        return;
    }
    for (const QString& cid : chain) {
        d->errors.remove(cid);
        if (!d->queue.contains(cid) && d->activeId != cid) {
            d->queue.append(cid);
        }
        Q_EMIT componentChanged(cid);
    }
    d->pump();
}

void ComponentStore::cancel(const QString& id)
{
    // Cancel pending `id` plus anything that depends on it.
    if (d->queue.contains(id)) {
        QStringList affected{ id };
        bool grew = true;
        while (grew) {
            grew = false;
            for (const PackageComponent& c : d->components) {
                if (affected.contains(c.id)) {
                    continue;
                }
                for (const QString& req : c.depends) {
                    if (affected.contains(req)) {
                        affected.append(c.id);
                        grew = true;
                        break;
                    }
                }
            }
        }
        for (const QString& cid : affected) {
            d->queue.removeAll(cid);
            d->errors.remove(cid);
            Q_EMIT componentChanged(cid);
        }
    }
    if (d->activeId == id) {
        d->cancelRequested = true;
        if (d->fileReply != nullptr) {
            d->fileReply->abort();
        } else {
            d->resetRun();
            Q_EMIT componentChanged(id);
            d->pump();
        }
    }
}

void ComponentStore::remove(const QString& id)
{
    const PackageComponent comp = d->find(id);
    if (comp.id.isEmpty() || d->activeId == id || d->queue.contains(id)) {
        return;
    }
    const QString root = QDir(modelsRoot()).absolutePath();
    QStringList dirs;
    for (const PackageFile& f : comp.files) {
        const QString target = QDir(root).filePath(f.path);
        QFile::remove(target);
        QFile::remove(target + QStringLiteral(".part"));
        QFile::remove(target + QStringLiteral(".unpack"));
        dirs.append(QFileInfo(target).absolutePath());
    }
    // Remove now-empty component directories, deepest first, never the root.
    std::sort(dirs.begin(), dirs.end(), [](const QString& a, const QString& b) {
        return a.size() > b.size();
    });
    dirs.removeDuplicates();
    for (const QString& dir : dirs) {
        if (dir.startsWith(root + '/') && dir != root) {
            QDir().rmdir(dir);
        }
    }
    d->errors.remove(id);
    Q_EMIT componentChanged(id);
}

} // namespace translate
