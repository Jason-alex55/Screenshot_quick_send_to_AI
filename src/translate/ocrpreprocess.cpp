// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ocrpreprocess.h"

#include <QColor>
#include <QPainter>

#include <algorithm>
#include <array>
#include <cmath>
#include <thread>
#include <vector>

namespace translate {

namespace {

// Runs `body(y0, y1)` over [0, rows) split across a few worker threads. The
// pixel passes below are pure row loops, so on a 1080p capture this is the
// difference between ~160 ms of single-threaded preprocessing and ~25 ms.
template<typename Body>
void parallelRows(int rows, Body body)
{
    const int cores = int(std::thread::hardware_concurrency());
    const int workers = qBound(1, cores > 1 ? cores - 1 : 1, 6);
    if (workers <= 1 || rows < 64) {
        body(0, rows);
        return;
    }
    std::vector<std::thread> pool;
    pool.reserve(workers - 1);
    const int chunk = (rows + workers - 1) / workers;
    for (int w = 0; w < workers; ++w) {
        const int y0 = w * chunk;
        const int y1 = qMin(rows, y0 + chunk);
        if (y0 >= y1) {
            break;
        }
        if (w + 1 < workers && y1 < rows) {
            pool.emplace_back([&body, y0, y1]() { body(y0, y1); });
        } else {
            body(y0, y1);
        }
    }
    for (std::thread& t : pool) {
        t.join();
    }
}

QImage makeRgb32(const QImage& source)
{
    return source.convertToFormat(QImage::Format_RGB32);
}

// Stretches the luminance range when the picture is flat (grey text on a light
// grey card is the usual case), leaving colourful content alone.
void stretchContrast(QImage& image)
{
    std::array<int, 256> histogram{};
    const int width = image.width();
    const int height = image.height();
    for (int y = 0; y < height; ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < width; ++x) {
            const QRgb p = row[x];
            const int luma = ((p >> 16 & 0xff) * 77 + (p >> 8 & 0xff) * 150 +
                              (p & 0xff) * 29) >>
                             8;
            ++histogram[luma];
        }
    }
    const int total = qMax(1, width * height);
    auto percentile = [&](qreal share) {
        int seen = 0;
        const int want = int(total * share);
        for (int i = 0; i < 256; ++i) {
            seen += histogram[i];
            if (seen >= want) {
                return i;
            }
        }
        return 255;
    };
    const int low = percentile(0.01);
    const int high = percentile(0.99);
    if (high - low >= 140 || high - low < 16) {
        return; // already has contrast, or is a flat block of colour
    }
    // Only a partial stretch: pushing to the full 0..255 would crush colour.
    const qreal gain = qMin<qreal>(2.2, 180.0 / (high - low));
    std::array<uchar, 256> lut{};
    for (int v = 0; v < 256; ++v) {
        const int out = qRound((v - low) * gain + 32);
        lut[size_t(v)] = uchar(qBound(0, out, 255));
    }
    // Detach (deep-copy if shared) on this thread before the row workers touch
    // scanLine() concurrently.
    (void)image.scanLine(0);
    parallelRows(height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            QRgb* row = reinterpret_cast<QRgb*>(image.scanLine(y));
            for (int x = 0; x < width; ++x) {
                const QRgb p = row[x];
                row[x] = qRgb(lut[size_t((p >> 16) & 0xff)],
                              lut[size_t((p >> 8) & 0xff)],
                              lut[size_t(p & 0xff)]);
            }
        }
    });
}

// 3x3 unsharp kernel [0 -1 0; -1 5 -1; 0 -1 0], blended at half strength.
// Channels are unpacked to ints once per pixel and the pass works on the
// packed QRgb directly; the general QColor helpers were the slow part.
void sharpenMild(QImage& image)
{
    const int width = image.width();
    const int height = image.height();
    if (width < 3 || height < 3) {
        return;
    }
    const QImage source = image;
    (void)image.scanLine(0); // detach before parallel writers
    parallelRows(height - 2, [&](int y0, int y1) {
        for (int y = y0 + 1; y < y1 + 1; ++y) {
            QRgb* row = reinterpret_cast<QRgb*>(image.scanLine(y));
            const QRgb* up =
              reinterpret_cast<const QRgb*>(source.constScanLine(y - 1));
            const QRgb* centre =
              reinterpret_cast<const QRgb*>(source.constScanLine(y));
            const QRgb* down =
              reinterpret_cast<const QRgb*>(source.constScanLine(y + 1));
            for (int x = 1; x < width - 1; ++x) {
                const QRgb c0 = centre[x];
                const QRgb u = up[x];
                const QRgb d = down[x];
                const QRgb l = centre[x - 1];
                const QRgb r = centre[x + 1];
                int out = 0xff000000u;
                for (int shift = 0; shift <= 16; shift += 8) {
                    const int cv = (c0 >> shift) & 0xff;
                    const int value = 5 * cv - ((u >> shift) & 0xff) -
                                      ((d >> shift) & 0xff) -
                                      ((l >> shift) & 0xff) -
                                      ((r >> shift) & 0xff);
                    int sharp = (cv + value + 1) / 2;
                    sharp = sharp < 0 ? 0 : (sharp > 255 ? 255 : sharp);
                    out |= sharp << shift;
                }
                row[x] = QRgb(out);
            }
        }
    });
}

} // namespace

PreparedImage prepareOcrImage(const QImage& source, const OcrOptions& options)
{
    PreparedImage prepared;
    if (source.isNull()) {
        return prepared;
    }
    QImage image = makeRgb32(source);
    const int longest = qMax(image.width(), image.height());
    qreal scale = 1.0;
    if (options.upscaleSmallMax > 1.0 && options.upscaleSmallBelow > 0 &&
        longest < options.upscaleSmallBelow && longest > 0) {
        scale = qBound<qreal>(
          1.0, qreal(options.upscaleSmallBelow) / longest, options.upscaleSmallMax);
        // Tiny images (an icon-sized region) get the full factor, not 8x.
        scale = qMin<qreal>(scale, options.upscaleSmallMax);
    }
    if (scale > 1.005) {
        image = image.scaled(qRound(image.width() * scale),
                             qRound(image.height() * scale),
                             Qt::IgnoreAspectRatio,
                             Qt::SmoothTransformation);
        prepared.upscaled = true;
    } else {
        scale = 1.0;
    }
    if (options.enhance) {
        stretchContrast(image);
        sharpenMild(image);
        prepared.enhanced = true;
    }
    prepared.image = image;
    prepared.scale = scale;
    return prepared;
}

} // namespace translate
