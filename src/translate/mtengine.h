// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QString>
#include <QStringList>

#include <memory>

namespace translate {

struct MtResult
{
    bool ok{ false };
    QString error;
    QStringList translations; // same order and size as the input lines
    qint64 loadMs{ 0 };       // model load, 0 when it was already resident
    qint64 translateMs{ 0 };
    qint64 totalMs{ 0 };
    bool modelWasLoaded{ false };
};

// OPUS-MT (Marian) models converted to CTranslate2 INT8, run through
// CTranslate2's C++ API with SentencePiece tokenisation. One language direction
// is kept in memory at a time: a model is 180-350 MB resident, and the
// directions are switched rarely. Everything is local; no network is touched.
class MtEngine
{
public:
    MtEngine();
    ~MtEngine();

    MtEngine(const MtEngine&) = delete;
    MtEngine& operator=(const MtEngine&) = delete;

    // Directory of the model for a direction under `modelsRoot`:
    // <modelsRoot>/translation/<zh-en|en-zh|zh-ja|ja-zh>/
    static QString modelDir(const QString& modelsRoot, const QString& direction);

    // Loads (or confirms) the model for `direction`. Used by the preload
    // setting and by startup warming; translate() calls it on demand too.
    bool preload(const QString& direction,
                 const QString& modelsRoot,
                 QString* error);
    bool isLoaded(const QString& direction) const;
    QString loadedDirection() const;

    // Translates a batch of lines with the model for `direction`. Throws
    // nothing: failures come back as MtResult::ok == false with a message that
    // names the missing model or the runtime failure.
    MtResult translate(const QString& direction,
                       const QString& modelsRoot,
                       const QStringList& texts);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace translate
