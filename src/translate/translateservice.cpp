// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "translateservice.h"

#include "ai/ailogging.h"
#include "deepseekengine.h"
#include "modelruntime.h"
#include "translationpolicy.h"

#include <QCryptographicHash>
#include <QDataStream>
#include "ocrengine.h"
#include "utils/confighandler.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QSettings>
#include <QStandardPaths>
#include <QThreadPool>

#include <atomic>

namespace translate {

namespace {

constexpr int kCacheCapacity = 2048;

QByteArray recognitionKey(const QImage& image, const OcrOptions& options, const QString& dir)
{
    QByteArray header;
    QDataStream data(&header, QIODevice::WriteOnly);
    data << dir << image.size() << int(image.format()) << image.colorTable()
         << options.upscaleSmallMax << options.upscaleSmallBelow << options.enhance
         << options.minConfidence << options.detMinSide << options.threads;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(header);
    // Skip uninitialised row padding. No image is held by this cache.
    const qsizetype width = (qsizetype(image.width()) * image.depth() + 7) / 8;
    for (int y = 0; y < image.height(); ++y)
        hash.addData(QByteArrayView(image.constScanLine(y), width));
    return hash.result();
}

} // namespace

struct TranslateService::Impl
{
    QMutex ocrMutex; // serialises OCR model load + inference
    QMutex mtMutex;  // serialises translator model switch + inference
    QMutex cacheMutex;
    QHash<QString, QString> cache;
    int cacheHits{ 0 };
    QByteArray lastOcrKey;
    OcrResult lastOcr;

    void remember(const QString& key, const QString& value)
    {
        if (value.trimmed().isEmpty()) return;
        if (cache.size() >= kCacheCapacity) {
            auto it = cache.begin();
            for (int n = 0; n < kCacheCapacity / 10 && it != cache.end(); ++n)
                it = cache.erase(it);
        }
        cache.insert(key, value);
    }

    // Guarded by the mutexes above; the atomics are readable from the UI.
    OcrEngine ocr;
    MtEngine mt;
    std::atomic<bool> ocrLoaded{ false };
    std::atomic<bool> ocrLoading{ false };
    std::atomic<bool> mtLoading{ false };
    mutable QMutex stateMutex;
    QString ocrError;
    QString mtDir;
    QString mtError;
    QString lastBackend;

    // The UI thread must not read MtEngine's members while a worker may be
    // switching models. "Loaded" is therefore tracked here, under stateMutex:
    // the direction that last succeeded and an empty error mean it is resident.
    bool mtLoaded(const QString& direction) const
    {
        QMutexLocker lock(&stateMutex);
        return !direction.isEmpty() && mtDir == direction && mtError.isEmpty();
    }
};

TranslateService::TranslateService()
  : d(std::make_unique<Impl>())
{
    d->cache.reserve(kCacheCapacity);
}

TranslateService::~TranslateService() = default;

TranslateService* TranslateService::instance()
{
    static TranslateService* service = new TranslateService();
    return service;
}

quint64 TranslateService::nextRequestId()
{
    static std::atomic<quint64> sequence{ 1 };
    return sequence.fetch_add(1, std::memory_order_relaxed);
}

QString TranslateService::modelsRoot() const
{
    return modelsRootDir();
}

void TranslateService::requestOcr(quint64 requestId,
                                  const QImage& image,
                                  const OcrOptions& options)
{
    const QString root = modelsRoot();
    QThreadPool::globalInstance()->start([this, requestId, image, options, root]() {
        OcrResult result;
        QMutexLocker lock(&d->ocrMutex);
        if (!d->ocr.isLoaded()) {
            d->ocrLoading = true;
            QString error;
            QElapsedTimer loadClock;
            loadClock.start();
            const bool ok = d->ocr.load(resolveOcrModelDir(root), options.threads, &error);
            d->ocrLoading = false;
            if (!ok) {
                QMutexLocker state(&d->stateMutex);
                d->ocrError = error;
                result.error = error;
                AiLog::warn(QStringLiteral("translate: OCR model load failed: %1").arg(error));
                QMetaObject::invokeMethod(
                  this,
                  [this, requestId, result, loadClock]() {
                      emit ocrFinished(requestId, result);
                  },
                  Qt::QueuedConnection);
                return;
            }
            d->ocrLoaded = true;
            QMutexLocker state(&d->stateMutex);
            d->ocrError.clear();
            const qint64 ms = loadClock.elapsed();
            QMetaObject::invokeMethod(
              this,
              [this, ok, ms]() { emit ocrReady(true, QString(), ms); },
              Qt::QueuedConnection);
            AiLog::info(QStringLiteral("translate: OCR models loaded in %1 ms").arg(ms));
        }
        const auto key = recognitionKey(image, options, d->ocr.modelDir());
        {
            QMutexLocker cacheLock(&d->cacheMutex);
            if (key == d->lastOcrKey) {
                result = d->lastOcr;
                result.preprocessMs = result.detectMs = result.recognizeMs = result.ocrMs = 0;
            }
        }
        if (!result.ok) {
            result = d->ocr.recognize(image, options);
            if (result.ok) {
                QMutexLocker cacheLock(&d->cacheMutex);
                d->lastOcrKey = key;
                d->lastOcr = result;
            }
        }
        AiLog::info(QStringLiteral("translate: OCR %1 lines in %2 ms "
                                   "(prep %3 det %4 rec %5)")
                      .arg(result.lines.size())
                      .arg(result.ocrMs)
                      .arg(result.preprocessMs)
                      .arg(result.detectMs)
                      .arg(result.recognizeMs));
        QMetaObject::invokeMethod(
          this,
          [this, requestId, result]() { emit ocrFinished(requestId, result); },
          Qt::QueuedConnection);
    });
}

void TranslateService::requestTranslate(quint64 requestId,
                                        const QString& direction,
                                        const QVector<QPair<int, QString>>& items)
{
    const QString root = modelsRoot();
    // Config is read on the calling (UI) thread; workers never touch QSettings.
    QString backend;
    DeepSeekConfig dsConfig;
    if (QCoreApplication::instance() != nullptr) {
        ConfigHandler config;
        backend = config.translateBackend().trimmed().toLower();
        dsConfig.apiKey = config.translateDeepSeekApiKey().trimmed();
        const QString base = config.translateDeepSeekBaseUrl().trimmed();
        if (!base.isEmpty()) {
            dsConfig.baseUrl = base;
        }
        const QString model = config.translateDeepSeekModel().trimmed();
        if (!model.isEmpty()) {
            dsConfig.model = model;
        }
    }
    if (backend != QStringLiteral("deepseek")) {
        backend = QStringLiteral("local");
    }
    QThreadPool::globalInstance()->start(
      [this, requestId, direction, items, root, backend, dsConfig]() mutable {
        QHash<int, QString> translations;
        QString error;
        qint64 totalMs = 0;
        QElapsedTimer totalClock;
        totalClock.start();

        // Cache first: a repeated screenshot, or the user switching the view
        // and asking again, must not touch the model. The backend is part of
        // the key so switching to the API does not reuse local results.
        QVector<QPair<int, QString>> missing;
        dsConfig.domain = translationDomain(items);
        const bool remote = backend == QStringLiteral("deepseek") && !dsConfig.apiKey.isEmpty();
        const QString localPrefix = QStringLiteral("local") + QChar(2) + root +
          QChar(2) + direction + QChar(2) + dsConfig.domain + QChar(1);
        QString cachePrefix = localPrefix;
        if (remote) {
            QByteArray context;
            QDataStream stream(&context, QIODevice::WriteOnly);
            stream << deepSeekEndpoint(dsConfig.baseUrl) << dsConfig.model << direction
                   << dsConfig.domain << items;
            cachePrefix = QStringLiteral("api") +
              QString::fromLatin1(QCryptographicHash::hash(context, QCryptographicHash::Sha256).toHex())
              + QChar(1);
        }
        auto keyFor = [&](const auto& item) {
            return cachePrefix + (remote ? QString::number(item.first) : item.second);
        };
        {
            QMutexLocker cacheLock(&d->cacheMutex);
            for (const auto& item : items) {
                const auto label = translateLabel(item.second, direction, dsConfig.domain);
                if (!label.isEmpty()) {
                    translations.insert(item.first, label);
                    continue;
                }
                const QString key = keyFor(item);
                const auto it = d->cache.constFind(key);
                if (it != d->cache.constEnd()) {
                    translations.insert(item.first, it.value());
                    ++d->cacheHits;
                } else {
                    missing.append(item);
                }
            }
        }

        QString backendInfo = remote ? QStringLiteral("DeepSeek API（%1）").arg(dsConfig.model)
                                     : QStringLiteral("本地模型");
        if (missing.isEmpty() && !items.isEmpty())
            backendInfo = QStringLiteral("术语表或缓存");
        QString deepSeekReason;
        if (!missing.isEmpty()) {
            QVector<QPair<int, QString>> remaining = missing;
            if (backend == QStringLiteral("deepseek")) {
                if (dsConfig.apiKey.isEmpty()) {
                    deepSeekReason = QStringLiteral("未填写 API Key");
                    backendInfo =
                      QStringLiteral("本地模型（DeepSeek：未填写 API Key）");
                    AiLog::warn(QStringLiteral(
                      "translate: deepseek selected but API key is empty; "
                      "falling back to local model"));
                } else {
                    QElapsedTimer apiClock;
                    apiClock.start();
                    const DeepSeekResult ds = translateWithDeepSeek(
                      direction, remaining, dsConfig);
                    if (!ds.translations.isEmpty()) {
                        QMutexLocker cacheLock(&d->cacheMutex);
                        QVector<QPair<int, QString>> left;
                        left.reserve(remaining.size());
                        for (const auto& item : remaining) {
                            const auto it = ds.translations.constFind(item.first);
                            if (it == ds.translations.constEnd()) {
                                left.append(item);
                                continue;
                            }
                            translations.insert(item.first, it.value());
                            d->remember(keyFor(item), it.value());
                        }
                        remaining = left;
                    }
                    if (ds.ok && remaining.isEmpty()) {
                        backendInfo =
                          QStringLiteral("DeepSeek API（%1）").arg(dsConfig.model);
                        AiLog::info(QStringLiteral(
                                      "translate: deepseek %1 items=%2 in %3 ms "
                                      "(model %4)")
                                      .arg(direction)
                                      .arg(missing.size())
                                      .arg(apiClock.elapsed())
                                      .arg(dsConfig.model));
                    } else if (!ds.ok) {
                        deepSeekReason = ds.error;
                        backendInfo = QStringLiteral(
                                        "本地模型（DeepSeek 回退：%1）")
                                        .arg(ds.error);
                        AiLog::warn(QStringLiteral(
                                      "translate: deepseek %1 failed in %2 ms: %3; "
                                      "falling back to local model")
                                      .arg(direction)
                                      .arg(apiClock.elapsed())
                                      .arg(ds.error));
                    } else {
                        backendInfo =
                          QStringLiteral("DeepSeek API + 本地模型（部分回退）");
                        AiLog::warn(QStringLiteral(
                                      "translate: deepseek %1 returned only %2/%3 "
                                      "items; rest translated locally")
                                      .arg(direction)
                                      .arg(missing.size() - remaining.size())
                                      .arg(missing.size()));
                    }
                }
            }
            if (!remaining.isEmpty()) {
                QStringList lines;
                lines.reserve(remaining.size());
                for (const auto& item : remaining) {
                    lines.append(item.second);
                }
                QMutexLocker mtLock(&d->mtMutex);
                d->mtLoading = true;
                MtResult mtResult = d->mt.translate(direction, root, lines);
                d->mtLoading = false;
                {
                    QMutexLocker state(&d->stateMutex);
                    d->mtDir = direction;
                    d->mtError = mtResult.ok ? QString() : mtResult.error;
                }
                if (!mtResult.ok) {
                    if (!deepSeekReason.isEmpty()) {
                        error = QStringLiteral("DeepSeek：%1；本地模型：%2")
                                  .arg(deepSeekReason, mtResult.error);
                    } else {
                        error = mtResult.error;
                    }
                    AiLog::warn(QStringLiteral("translate: %1 failed: %2")
                                  .arg(direction, error));
                } else {
                    AiLog::info(QStringLiteral("translate: %1 lines=%2 in %3 ms "
                                               "(load %4 ms, model loaded=%5, batch %6 ms)")
                                  .arg(direction)
                                  .arg(remaining.size())
                                  .arg(mtResult.totalMs)
                                  .arg(mtResult.loadMs)
                                  .arg(mtResult.modelWasLoaded ? QStringLiteral("yes")
                                                               : QStringLiteral("no"))
                                  .arg(mtResult.translateMs));
                    QMutexLocker cacheLock(&d->cacheMutex);
                    for (int i = 0; i < remaining.size() &&
                                    i < mtResult.translations.size();
                         ++i) {
                        translations.insert(remaining[i].first,
                                            mtResult.translations[i]);
                        d->remember(localPrefix + remaining[i].second, mtResult.translations[i]);
                    }
                }
            }
        }
        {
            QMutexLocker state(&d->stateMutex);
            d->lastBackend = backendInfo;
        }
        totalMs = totalClock.elapsed();
        QMetaObject::invokeMethod(
          this,
          [this, requestId, direction, translations, error, totalMs]() {
              emit translateFinished(requestId, direction, translations, error, totalMs);
          },
          Qt::QueuedConnection);
    });
}

void TranslateService::preloadOcr()
{
    if (d->ocrLoaded) {
        emit ocrReady(true, QString(), 0);
        return;
    }
    const QString root = modelsRoot();
    QThreadPool::globalInstance()->start([this, root]() {
        QMutexLocker lock(&d->ocrMutex);
        if (d->ocr.isLoaded()) {
            QMetaObject::invokeMethod(
              this, [this]() { emit ocrReady(true, QString(), 0); }, Qt::QueuedConnection);
            return;
        }
        d->ocrLoading = true;
        QString error;
        QElapsedTimer clock;
        clock.start();
        const bool ok = d->ocr.load(resolveOcrModelDir(root), 0, &error);
        d->ocrLoading = false;
        d->ocrLoaded = ok;
        {
            QMutexLocker state(&d->stateMutex);
            d->ocrError = ok ? QString() : error;
        }
        const qint64 ms = clock.elapsed();
        if (ok) {
            AiLog::info(QStringLiteral("translate: OCR preloaded in %1 ms").arg(ms));
        } else {
            AiLog::warn(QStringLiteral("translate: OCR preload failed: %1").arg(error));
        }
        QMetaObject::invokeMethod(
          this,
          [this, ok, error, ms]() { emit ocrReady(ok, error, ms); },
          Qt::QueuedConnection);
    });
}

void TranslateService::preloadTranslation(const QString& direction)
{
    if (direction.isEmpty() || d->mtLoaded(direction)) {
        emit mtReady(direction, true, QString(), 0);
        return;
    }
    const QString root = modelsRoot();
    QThreadPool::globalInstance()->start([this, root, direction]() {
        QMutexLocker lock(&d->mtMutex);
        QString error;
        QElapsedTimer clock;
        clock.start();
        d->mtLoading = true;
        const bool ok = d->mt.preload(direction, root, &error);
        d->mtLoading = false;
        {
            QMutexLocker state(&d->stateMutex);
            d->mtDir = direction;
            d->mtError = ok ? QString() : error;
        }
        const qint64 ms = clock.elapsed();
        if (ok) {
            AiLog::info(QStringLiteral("translate: %1 model preloaded in %2 ms")
                          .arg(direction)
                          .arg(ms));
        }
        QMetaObject::invokeMethod(
          this,
          [this, direction, ok, error, ms]() {
              emit mtReady(direction, ok, error, ms);
          },
          Qt::QueuedConnection);
    });
}

bool TranslateService::isOcrLoaded() const
{
    return d->ocrLoaded;
}

bool TranslateService::isOcrLoading() const
{
    return d->ocrLoading;
}

QString TranslateService::ocrError() const
{
    QMutexLocker lock(&d->stateMutex);
    return d->ocrError;
}

bool TranslateService::isMtLoaded(const QString& direction) const
{
    return d->mtLoaded(direction);
}

bool TranslateService::isMtLoading(const QString& direction) const
{
    QMutexLocker lock(&d->stateMutex);
    return d->mtLoading && d->mtDir == direction;
}

QString TranslateService::mtError(const QString& direction) const
{
    QMutexLocker lock(&d->stateMutex);
    return d->mtDir == direction ? d->mtError : QString();
}

QString TranslateService::lastBackendInfo() const
{
    QMutexLocker lock(&d->stateMutex);
    return d->lastBackend;
}

int TranslateService::cacheSize() const
{
    QMutexLocker lock(&d->cacheMutex);
    return d->cache.size();
}

int TranslateService::cacheHits() const
{
    QMutexLocker lock(&d->cacheMutex);
    return d->cacheHits;
}

void TranslateService::clearCache()
{
    QMutexLocker lock(&d->cacheMutex);
    d->cache.clear();
    d->lastOcrKey.clear();
    d->lastOcr = {};
    d->cacheHits = 0;
}

} // namespace translate
