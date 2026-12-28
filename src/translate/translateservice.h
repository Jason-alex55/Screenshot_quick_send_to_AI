// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "mtengine.h"
#include "ocrtypes.h"

#include <QHash>
#include <QImage>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

namespace translate {

// Process-wide owner of the OCR and translation engines.
//
// Everything heavy (model load, inference) runs on worker threads from Qt's
// thread pool; the UI never waits. Models are loaded once and stay resident:
// OCR on the first request (or at startup when preload is on), one language
// direction of the translator at a time. Results come back through signals
// tagged with the caller's request id, so a window that has been closed simply
// ignores stale answers.
class TranslateService : public QObject
{
    Q_OBJECT
public:
    static TranslateService* instance();
    // Signals are broadcast to all capture windows, including new windows
    // opened while an earlier inference is still finishing.
    static quint64 nextRequestId();

    // AISHOT_MODELS_DIR, then the config value, then <AppDataLocation>/models.
    QString modelsRoot() const;

    // Starts backend work. Returns immediately.
    void requestOcr(quint64 requestId, const QImage& image,
                    const OcrOptions& options = OcrOptions());
    // `items` = (line id, source text) for every line to translate.
    void requestTranslate(quint64 requestId,
                          const QString& direction,
                          const QVector<QPair<int, QString>>& items);
    // Loads models ahead of time (called at startup when the preload options
    // are on). Each emits the matching *Ready signal when finished.
    void preloadOcr();
    void preloadTranslation(const QString& direction);

    bool isOcrLoaded() const;
    bool isOcrLoading() const;
    QString ocrError() const;
    bool isMtLoaded(const QString& direction) const;
    bool isMtLoading(const QString& direction) const;
    QString mtError(const QString& direction) const;
    // Which engine served the most recent translation request: "本地模型" or
    // "DeepSeek API" (may name a fallback reason, e.g. "本地模型（DeepSeek：…）").
    QString lastBackendInfo() const;

    int cacheSize() const;
    int cacheHits() const;
    void clearCache();

signals:
    void ocrReady(bool ok, const QString& error, qint64 ms);
    void mtReady(const QString& direction, bool ok, const QString& error, qint64 ms);
    void ocrFinished(quint64 requestId, const translate::OcrResult& result);
    // translations: line id -> translated text (lines already in the target
    // language or with no letters are simply absent). `error` is non-empty when
    // the model could not be loaded or inference failed.
    void translateFinished(quint64 requestId,
                           const QString& direction,
                           const QHash<int, QString>& translations,
                           const QString& error,
                           qint64 totalMs);

private:
    TranslateService();
    ~TranslateService() override;

    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace translate
