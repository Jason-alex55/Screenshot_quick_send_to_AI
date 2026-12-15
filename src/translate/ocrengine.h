// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "ocrtypes.h"

#include <QImage>
#include <QString>

#include <memory>

namespace translate {

// PP-OCR (detection + recognition) through ONNX Runtime, CPU only, entirely
// local. Load once, call recognize() as often as needed; recognize() is safe to
// call from a worker thread but the engine itself is not shared concurrently
// (the service serialises calls).
class OcrEngine
{
public:
    OcrEngine();
    ~OcrEngine();

    OcrEngine(const OcrEngine&) = delete;
    OcrEngine& operator=(const OcrEngine&) = delete;

    // `modelDir` holds det.onnx and rec.onnx (cls.onnx is optional and unused:
    // screenshot text is upright). Fills `error` with a human-readable reason
    // naming the missing file.
    bool load(const QString& modelDir, int threads, QString* error);
    bool isLoaded() const;
    QString modelDir() const;

    OcrResult recognize(const QImage& image,
                        const OcrOptions& options = OcrOptions());

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// The path OCR model files are expected in under `modelsRoot`.
QString ocrModelDir(const QString& modelsRoot);

} // namespace translate
