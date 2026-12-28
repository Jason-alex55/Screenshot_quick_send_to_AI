// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ocrengine.h"

#include "ocrpreprocess.h"
#include "textanalysis.h"

#include <onnxruntime_cxx_api.h>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>
#include <QThread>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace translate {

QString ocrModelDir(const QString& modelsRoot)
{
    return QDir(modelsRoot).filePath(QStringLiteral("ocr"));
}

namespace {
bool hasOcrModels(const QString& dir)
{
    return QFileInfo::exists(QDir(dir).filePath(QStringLiteral("det.onnx"))) &&
           QFileInfo::exists(QDir(dir).filePath(QStringLiteral("rec.onnx")));
}
} // namespace

QString resolveOcrModelDir(const QString& modelsRoot)
{
    const QString configured = ocrModelDir(modelsRoot);
    if (hasOcrModels(configured)) {
        return configured;
    }
    if (QCoreApplication::instance() != nullptr) {
        const QString bundled =
          QDir(QCoreApplication::applicationDirPath())
            .filePath(QStringLiteral("models/ocr"));
        if (hasOcrModels(bundled)) {
            return bundled;
        }
    }
    return configured;
}

namespace {

QString ortFailure(const char* step, const Ort::Exception& e)
{
    return QStringLiteral("ONNX Runtime 在%1时出错：%2")
      .arg(QString::fromLatin1(step), QString::fromUtf8(e.what()));
}

// Loads the character table from the recognition model metadata: the PP-OCR
// export carries it under "character", one character per line. Falls back to
// ppocr_keys_v1.txt beside the models, which is what the upstream export has.
bool loadCharacters(const Ort::ModelMetadata& metadata,
                    const QString& modelDir,
                    QVector<QString>* chars,
                    QString* error)
{
    QString table;
    try {
        Ort::AllocatorWithDefaultOptions allocator;
        auto value = metadata.LookupCustomMetadataMapAllocated("character",
                                                              allocator);
        if (value != nullptr) {
            table = QString::fromUtf8(value.get());
        }
    } catch (const Ort::Exception&) {
        // No metadata: try the text file below.
    }
    if (table.isEmpty()) {
        const QString path =
          QDir(modelDir).filePath(QStringLiteral("ppocr_keys_v1.txt"));
        QFile file(path);
        if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            table = QString::fromUtf8(file.readAll());
        }
    }
    if (table.isEmpty()) {
        *error = QStringLiteral("识别模型里没有字符表（元数据 character 缺失，也找不到 "
                                "ppocr_keys_v1.txt）：无法解码识别结果");
        return false;
    }
    QStringList parts = table.split(QLatin1Char('\n'));
    // The exported metadata ends with a newline on some models and not on
    // others; strip the empty tail only.
    while (!parts.isEmpty() && parts.last().isEmpty()) {
        parts.removeLast();
    }
    if (parts.isEmpty()) {
        *error = QStringLiteral("识别模型的字符表是空的");
        return false;
    }
    chars->clear();
    chars->reserve(parts.size() + 1);
    for (const QString& part : parts) {
        chars->append(part);
    }
    // CTC index 0 is the blank; the dictionary starts at 1 and PP-OCR appends
    // a space as the final class.
    chars->append(QStringLiteral(" "));
    return true;
}

float bgrAt(const QRgb p, int channel)
{
    // Matches the preprocessing the model was exported for: OpenCV's BGR order
    // with the ImageNet mean/std applied in that order.
    switch (channel) {
        case 0:
            return qBlue(p) / 255.0f;
        case 1:
            return qGreen(p) / 255.0f;
        default:
            return qRed(p) / 255.0f;
    }
}

// Detection input tensor: resized RGB32 image -> NCHW float, BGR-normalised.
std::vector<float> makeDetTensor(const QImage& image,
                                 int* outW,
                                 int* outH,
                                 int targetW,
                                 int targetH)
{
    static const float mean[3] = { 0.485f, 0.456f, 0.406f };
    static const float invStd[3] = { 1.0f / 0.229f,
                                     1.0f / 0.224f,
                                     1.0f / 0.225f };
    *outW = targetW;
    *outH = targetH;
    const size_t plane = size_t(targetW) * size_t(targetH);
    std::vector<float> tensor(plane * 3);
    for (int y = 0; y < targetH; ++y) {
        // nearest vertical sample from the source; the image has already been
        // resized smoothly to the network size by the caller.
        const QRgb* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < targetW; ++x) {
            const QRgb p = row[x];
            const size_t index = size_t(y) * size_t(targetW) + size_t(x);
            for (int c = 0; c < 3; ++c) {
                const float v = (bgrAt(p, c) - mean[c]) * invStd[c];
                // cv2 BGR order: channel 0 = blue, 1 = green, 2 = red.
                tensor[size_t(c) * plane + index] = v;
            }
        }
    }
    return tensor;
}

// Recognition input tensor: crop -> NCHW float biased to 48 rows.
std::vector<float> makeRecTensor(const QImage& crop, int targetW)
{
    constexpr int kHeight = 48;
    const size_t plane = size_t(targetW) * size_t(kHeight);
    std::vector<float> tensor(plane * 3, 0.0f);
    for (int y = 0; y < kHeight; ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(crop.constScanLine(y));
        for (int x = 0; x < targetW && x < crop.width(); ++x) {
            const QRgb p = row[x];
            const size_t index = size_t(y) * size_t(targetW) + size_t(x);
            for (int c = 0; c < 3; ++c) {
                const float v =
                  bgrAt(p, c) * 2.0f - 1.0f; // (p/255 - 0.5) / 0.5
                tensor[size_t(c) * plane + index] = v;
            }
        }
    }
    return tensor;
}

struct RawBox
{
    QRectF rect; // prepared-image coordinates
    qreal score{ 0.0 };
};

// Connected components of the probability map with 8-connectivity. PP-OCR's
// detection head produces one blob per text line (the shrink map keeps a line
// connected), so a union-find over thresholded pixels is the contour pass the
// upstream OpenCV implementation uses, without pulling OpenCV in.
QVector<RawBox> detectBoxes(const float* prob,
                            int w,
                            int h,
                            float thresh,
                            float boxThresh,
                            float unclipRatio)
{
    QVector<RawBox> boxes;
    if (prob == nullptr || w <= 0 || h <= 0) {
        return boxes;
    }
    std::vector<uint8_t> visited(size_t(w) * size_t(h), 0);
    std::vector<int> stack;
    stack.reserve(1024);
    for (int sy = 0; sy < h; ++sy) {
        for (int sx = 0; sx < w; ++sx) {
            const size_t start = size_t(sy) * w + sx;
            if (visited[start] || prob[start] < thresh) {
                continue;
            }
            visited[start] = 1;
            stack.clear();
            stack.push_back(int(start));
            int minX = sx;
            int maxX = sx;
            int minY = sy;
            int maxY = sy;
            int area = 0;
            double sum = 0.0;
            while (!stack.empty()) {
                const int at = stack.back();
                stack.pop_back();
                const int x = at % w;
                const int y = at / w;
                ++area;
                sum += prob[at];
                minX = qMin(minX, x);
                maxX = qMax(maxX, x);
                minY = qMin(minY, y);
                maxY = qMax(maxY, y);
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dy == 0) {
                            continue;
                        }
                        const int nx = x + dx;
                        const int ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h) {
                            continue;
                        }
                        const size_t next = size_t(ny) * w + nx;
                        if (!visited[next] && prob[next] >= thresh) {
                            visited[next] = 1;
                            stack.push_back(int(next));
                        }
                    }
                }
            }
            const double score = area > 0 ? sum / area : 0.0;
            const double bw = maxX - minX + 1;
            const double bh = maxY - minY + 1;
            if (score < boxThresh || bw < 3 || bh < 3) {
                continue;
            }
            // DB unclip: grow the shrunken kernel back to the line box. The
            // axis-aligned approximation is exact enough for screenshots, where
            // text lines are horizontal.
            const double distance = (bw * bh * unclipRatio) / (2.0 * (bw + bh));
            QRectF rect(minX - distance,
                        minY - distance,
                        bw + 2.0 * distance,
                        bh + 2.0 * distance);
            rect &= QRectF(0, 0, w, h);
            if (rect.width() < 3 || rect.height() < 3) {
                continue;
            }
            boxes.append({ rect, score });
            if (boxes.size() >= 1000) {
                return boxes;
            }
        }
    }
    return boxes;
}

} // namespace

struct OcrEngine::Impl
{
    Impl()
      : env(ORT_LOGGING_LEVEL_WARNING, "aishot-ocr")
    {}

    Ort::Env env;
    Ort::SessionOptions sessionOptions;
    std::unique_ptr<Ort::Session> det;
    std::unique_ptr<Ort::Session> rec;
    std::string detInput;
    std::string detOutput;
    std::string recInput;
    std::string recOutput;
    QVector<QString> characters;
    QString dir;
    bool loaded{ false };

    // Recognises one crop, returned scaled to 48 rows already. Empty text means
    // the crop held nothing readable.
    std::pair<QString, qreal> recognizeCrop(const QImage& crop) const
    {
        if (crop.isNull() || crop.height() < 4 || crop.width() < 2) {
            return { QString(), 0.0 };
        }
        const qreal ratio = qreal(crop.width()) / qreal(crop.height());
        int targetW = int(std::ceil(48.0 * ratio));
        targetW = qBound(8, targetW, 1600);
        QImage scaledWidth = crop;
        if (targetW < crop.width() * 48 / qMax(1, crop.height())) {
            const int wantedW = targetW;
            scaledWidth = crop.scaled(wantedW,
                                      48,
                                      Qt::IgnoreAspectRatio,
                                      Qt::SmoothTransformation);
        } else {
            const int naturalW =
              qBound(1, int(std::round(48.0 * ratio)), targetW);
            scaledWidth = crop.scaled(naturalW,
                                      48,
                                      Qt::IgnoreAspectRatio,
                                      Qt::SmoothTransformation);
        }
        std::vector<float> tensor = makeRecTensor(scaledWidth, targetW);
        std::array<int64_t, 4> shape{ 1, 3, 48, targetW };
        Ort::MemoryInfo memory =
          Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value input = Ort::Value::CreateTensor<float>(
          memory, tensor.data(), tensor.size(), shape.data(), shape.size());
        const char* inputNames[] = { recInput.c_str() };
        const char* outputNames[] = { recOutput.c_str() };
        auto outputs =
          rec->Run(Ort::RunOptions{ nullptr }, inputNames, &input, 1, outputNames, 1);
        if (outputs.empty()) {
            return { QString(), 0.0 };
        }
        auto info = outputs[0].GetTensorTypeAndShapeInfo();
        const std::vector<int64_t> outShape = info.GetShape();
        if (outShape.size() != 3) {
            return { QString(), 0.0 };
        }
        const int steps = int(outShape[1]);
        const int classes = int(outShape[2]);
        const float* data = outputs[0].GetTensorData<float>();
        QString text;
        double confidenceSum = 0.0;
        int confidenceCount = 0;
        int previous = -1;
        for (int t = 0; t < steps; ++t) {
            const float* row = data + size_t(t) * size_t(classes);
            int best = 0;
            float bestProb = row[0];
            for (int c = 1; c < classes; ++c) {
                if (row[c] > bestProb) {
                    bestProb = row[c];
                    best = c;
                }
            }
            if (best != 0 && best != previous) {
                const int charIndex = best - 1;
                if (charIndex >= 0 && charIndex < characters.size()) {
                    text += characters.at(charIndex);
                    confidenceSum += bestProb;
                    ++confidenceCount;
                }
            }
            previous = best;
        }
        const qreal confidence =
          confidenceCount > 0 ? confidenceSum / confidenceCount : 0.0;
        return { text.trimmed(), confidence };
    }
};

OcrEngine::OcrEngine()
  : d(std::make_unique<Impl>())
{}

OcrEngine::~OcrEngine() = default;

bool OcrEngine::isLoaded() const
{
    return d != nullptr && d->loaded;
}

QString OcrEngine::modelDir() const
{
    return d != nullptr ? d->dir : QString();
}

bool OcrEngine::load(const QString& modelDir, int threads, QString* error)
{
    if (d->loaded) {
        return true;
    }
    const QString detPath = QDir(modelDir).filePath(QStringLiteral("det.onnx"));
    const QString recPath = QDir(modelDir).filePath(QStringLiteral("rec.onnx"));
    for (const QString& path : { detPath, recPath }) {
        if (!QFileInfo::exists(path)) {
            if (error != nullptr) {
                *error = QStringLiteral("找不到 OCR 模型文件：%1。请把 det.onnx、"
                                        "rec.onnx 放到模型目录的 ocr 子目录下，"
                                        "或在 设置 → 翻译 里修改模型目录")
                           .arg(QDir::toNativeSeparators(path));
            }
            return false;
        }
    }
    try {
        d->sessionOptions = Ort::SessionOptions();
        const int wanted =
          threads > 0 ? threads
                      : qBound(2, QThread::idealThreadCount() - 1, 6);
        d->sessionOptions.SetIntraOpNumThreads(wanted);
        d->sessionOptions.SetInterOpNumThreads(1);
        d->sessionOptions.SetGraphOptimizationLevel(
          GraphOptimizationLevel::ORT_ENABLE_ALL);
        // Let idle worker threads sleep instead of spin-waiting between runs.
        // The default spinning kept every core busy after inference returned
        // and starved the UI thread while results were being handed back.
        d->sessionOptions.AddConfigEntry("session.intra_op.allow_spinning", "0");
        d->sessionOptions.AddConfigEntry("session.inter_op.allow_spinning", "0");
        d->det = std::make_unique<Ort::Session>(
          d->env, detPath.toStdWString().c_str(), d->sessionOptions);
        d->rec = std::make_unique<Ort::Session>(
          d->env, recPath.toStdWString().c_str(), d->sessionOptions);
        Ort::AllocatorWithDefaultOptions allocator;
        d->detInput = d->det->GetInputNameAllocated(0, allocator).get();
        d->detOutput = d->det->GetOutputNameAllocated(0, allocator).get();
        d->recInput = d->rec->GetInputNameAllocated(0, allocator).get();
        d->recOutput = d->rec->GetOutputNameAllocated(0, allocator).get();
        QString dictError;
        if (!loadCharacters(
              d->rec->GetModelMetadata(), modelDir, &d->characters, &dictError)) {
            if (error != nullptr) {
                *error = dictError;
            }
            d->det.reset();
            d->rec.reset();
            return false;
        }
    } catch (const Ort::Exception& e) {
        if (error != nullptr) {
            *error = ortFailure(QStringLiteral("加载 OCR 模型").toUtf8().constData(), e);
        }
        d->det.reset();
        d->rec.reset();
        return false;
    } catch (const std::exception& e) {
        if (error != nullptr) {
            *error = QStringLiteral("加载 OCR 模型失败：%1")
                       .arg(QString::fromUtf8(e.what()));
        }
        d->det.reset();
        d->rec.reset();
        return false;
    }
    d->dir = modelDir;
    d->loaded = true;
    return true;
}

OcrResult OcrEngine::recognize(const QImage& image, const OcrOptions& options)
{
    QElapsedTimer whole;
    whole.start();
    OcrResult result;
    if (image.isNull()) {
        result.error = QStringLiteral("OCR 输入为空");
        return result;
    }
    result.imageSize = image.size();
    if (!d->loaded) {
        result.error = QStringLiteral("OCR 模型尚未加载");
        return result;
    }

    try {
        QElapsedTimer prepClock;
        prepClock.start();
        const PreparedImage prepared = prepareOcrImage(image, options);
        const QImage& source = prepared.image;
        const int W = source.width();
        const int H = source.height();
        result.upscale = prepared.scale;
        result.enhanced = prepared.enhanced;
        result.preprocessMs = prepClock.elapsed();

        // ---- detection -------------------------------------------------------
        QElapsedTimer detClock;
        detClock.start();
        // Detection cost grows with the area fed to the detector. Captures are
        // handled in three bands:
        //   * small regions share one scaling budget with prepareOcrImage.
        //     Enlarging twice can split English lines into individual words;
        //   * normal window captures keep native resolution;
        //   * full-screen / high-DPI shots (long side > 1100 px) are scaled so
        //     the long side is about 1024 px. On the 1080p reference capture
        //     this takes detection from ~1.3 s (1920x1088 input) to ~0.3 s
        //     (1024x576 input) while still finding every text line; the rec
        //     crops are taken from the untouched prepared image, so glyph
        //     fidelity is unaffected.
        constexpr int kLargeDetLongSide = 1024;
        qreal detScale = 1.0;
        const int longer = qMax(W, H);
        if (longer > 0 && longer < 700) {
            const qreal remaining = options.upscaleSmallMax / prepared.scale;
            detScale = qMax<qreal>(1.0, qMin(remaining, qreal(options.detMinSide) / longer));
        } else if (longer > 1100) {
            detScale = qreal(kLargeDetLongSide) / qreal(longer);
        }
        auto roundTo = [](qreal v) {
            return qMax(32, int(std::lround(v / 32.0)) * 32);
        };
        const int detW = roundTo(W * detScale);
        const int detH = roundTo(H * detScale);
        const QImage normalized =
          source.scaled(detW, detH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        int tensorW = 0;
        int tensorH = 0;
        std::vector<float> detTensor =
          makeDetTensor(normalized, &tensorW, &tensorH, detW, detH);
        std::array<int64_t, 4> detShape{ 1, 3, detH, detW };
        Ort::MemoryInfo memory =
          Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value detInputValue = Ort::Value::CreateTensor<float>(
          memory, detTensor.data(), detTensor.size(), detShape.data(), 4);
        const char* detIn[] = { d->detInput.c_str() };
        const char* detOut[] = { d->detOutput.c_str() };
        auto detOutputs = d->det->Run(Ort::RunOptions{ nullptr },
                                      detIn,
                                      &detInputValue,
                                      1,
                                      detOut,
                                      1);
        if (detOutputs.empty()) {
            result.error = QStringLiteral("文字检测模型没有输出");
            return result;
        }
        const std::vector<int64_t> probShape =
          detOutputs[0].GetTensorTypeAndShapeInfo().GetShape();
        if (probShape.size() != 4) {
            result.error = QStringLiteral("文字检测输出形状异常");
            return result;
        }
        const int pw = int(probShape[3]);
        const int ph = int(probShape[2]);
        const float* prob = detOutputs[0].GetTensorData<float>();
        const QVector<RawBox> boxes =
          detectBoxes(prob, pw, ph, 0.3f, 0.5f, 1.6f);
        result.detectMs = detClock.elapsed();

        // RawBox coordinates are in the probability map (pw x ph), which maps
        // back to the prepared image by (W/pw, H/ph) and then to the original
        // screenshot by /prepared.scale.
        const qreal toPrepX = qreal(W) / qMax(1, pw);
        const qreal toPrepY = qreal(H) / qMax(1, ph);
        const qreal toOrigX = toPrepX / prepared.scale;
        const qreal toOrigY = toPrepY / prepared.scale;

        // ---- recognition -----------------------------------------------------
        QElapsedTimer recClock;
        recClock.start();
        QVector<OcrLine> lines;
        // Bound extra work to short, uncertain crops. No second detection pass.
        int retries = boxes.size() > 8 ? 2 : 1;
        lines.reserve(boxes.size());
        for (const RawBox& raw : boxes) {
            const QRectF prepRect(raw.rect.x() * toPrepX,
                                  raw.rect.y() * toPrepY,
                                  raw.rect.width() * toPrepX,
                                  raw.rect.height() * toPrepY);
            // A 2 px rim helps the recogniser see anti-aliased stroke edges.
            QRect cropRect = prepRect.toAlignedRect().adjusted(-2, -2, 2, 2);
            cropRect &= QRect(0, 0, W, H);
            if (cropRect.width() < 4 || cropRect.height() < 4) {
                continue;
            }
            const QImage crop = source.copy(cropRect);
            auto [text, confidence] = d->recognizeCrop(crop);
            const bool small = prepRect.height() / prepared.scale < 17;
            if (retries > 0 && options.enhance && crop.width() <= crop.height() * 12 &&
                confidence < (small ? 0.78 : 0.60) && (small || confidence > 0.2)) {
                --retries;
                // Tighter rim, local contrast and a fresh sample from the
                // original. This avoids sharpening an already enhanced crop.
                const QRect region = QRectF(raw.rect.x() * toOrigX, raw.rect.y() * toOrigY,
                                             raw.rect.width() * toOrigX, raw.rect.height() * toOrigY)
                                       .toAlignedRect().intersected(image.rect());
                if (region.height() >= 5 && region.width() >= 5) {
                    OcrOptions retry = options;
                    retry.upscaleSmallMax = small ? 2.5 : 1.;
                    const auto alternative = prepareOcrImage(image.copy(region), retry);
                    const auto [candidate, score] = d->recognizeCrop(alternative.image);
                    if (!candidate.isEmpty() && candidate.size() * 2 >= text.size() &&
                        score >= qMax(0.60, confidence + 0.06)) {
                        text = candidate;
                        confidence = score;
                    }
                }
            }
            if (text.isEmpty() || confidence < options.minConfidence) {
                continue;
            }
            OcrLine line;
            line.text = text;
            line.confidence = confidence;
            const QRect origRect(
              qRound(raw.rect.x() * toOrigX),
              qRound(raw.rect.y() * toOrigY),
              qRound(raw.rect.width() * toOrigX),
              qRound(raw.rect.height() * toOrigY));
            line.box = origRect.intersected(QRect(QPoint(0, 0), image.size()));
            if (line.box.width() < 3 || line.box.height() < 3) {
                continue;
            }
            lines.append(line);
        }
        result.recognizeMs = recClock.elapsed();
        organizeReadingOrder(&lines);
        result.lines = lines;
        result.ok = true;
    } catch (const Ort::Exception& e) {
        result.ok = false;
        result.error =
          ortFailure(QStringLiteral("推理").toUtf8().constData(), e);
    } catch (const std::exception& e) {
        result.ok = false;
        result.error =
          QStringLiteral("OCR 推理失败：%1").arg(QString::fromUtf8(e.what()));
    }
    result.ocrMs = whole.elapsed();
    return result;
}

} // namespace translate
