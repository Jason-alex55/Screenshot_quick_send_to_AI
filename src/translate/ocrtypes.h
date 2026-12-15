// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QRect>
#include <QSize>
#include <QString>
#include <QVector>

namespace translate {

// One line of text found by OCR.
//
// All coordinates are in the *original screenshot* pixel space: the same space
// the QImage handed to the engine lives in. Never mix scaled display coordinates
// in here - a translated patch is only correct if the box it covers is in the
// same pixels as the picture underneath it.
struct OcrLine
{
    QString text;
    QRect box; // x, y, width, height in screenshot pixels
    qreal confidence{ 0.0 };
    int lineId{ -1 };
    int blockId{ -1 };
    int paragraphId{ -1 };

    // The JSON shape the integration contract asks for: text, box as
    // [left, top, right, bottom], confidence, line_id.
    QJsonObject toJson() const
    {
        QJsonObject object;
        object.insert(QStringLiteral("text"), text);
        object.insert(QStringLiteral("box"),
                      QJsonArray{ box.x(),
                                  box.y(),
                                  box.x() + box.width(),
                                  box.y() + box.height() });
        object.insert(QStringLiteral("confidence"), confidence);
        object.insert(QStringLiteral("line_id"), lineId);
        object.insert(QStringLiteral("block_id"), blockId);
        object.insert(QStringLiteral("paragraph_id"), paragraphId);
        return object;
    }
};

struct OcrOptions
{
    // Small selections are upscaled before detection: mobile PP-OCR was trained
    // on screenshots, not on 200 px crops of a button.
    qreal upscaleSmallMax{ 2.0 };
    int upscaleSmallBelow{ 900 }; // longest side below this is upscaled
    // Mild contrast stretch + unsharp mask. Never binarises: coloured text on a
    // tinted background has to survive.
    bool enhance{ true };
    // Lines below this are dropped as noise. Lines between this and 0.6 are
    // kept and reported as low-confidence.
    qreal minConfidence{ 0.30 };
    // Detection runs at its native size when the image is larger than this;
    // smaller images are grown to this side (capped by upscaleSmallMax).
    int detMinSide{ 960 };
    int threads{ 0 }; // 0 = ONNX Runtime's default
};

struct OcrResult
{
    bool ok{ false };
    QString error;
    QVector<OcrLine> lines;
    QSize imageSize;
    qint64 preprocessMs{ 0 };
    qint64 detectMs{ 0 };
    qint64 recognizeMs{ 0 };
    qint64 ocrMs{ 0 };
    qreal upscale{ 1.0 };
    bool enhanced{ false };

    bool isEmpty() const { return lines.isEmpty(); }
    QString plainText() const;
    QJsonObject toJson() const;
    int lowConfidenceCount() const;
};

} // namespace translate
