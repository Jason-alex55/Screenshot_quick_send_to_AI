// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "ocrtypes.h"

#include <QImage>

namespace translate {

struct PreparedImage
{
    QImage image; // RGB32, the pixels the OCR engine sees
    qreal scale{ 1.0 }; // prepared pixels = original pixels * scale
    bool enhanced{ false };
    bool upscaled{ false };
};

// Light preprocessing before OCR, on purpose without binarisation:
//  * small selections are upscaled (up to 2x) so the mobile detector sees the
//    same stroke thickness it was trained on;
//  * low-contrast images get a mild luminance stretch and everything gets a
//    gentle unsharp mask - enough for grey-on-grey UI text, harmless for
//    coloured text on a tinted background.
PreparedImage prepareOcrImage(const QImage& source, const OcrOptions& options);

} // namespace translate
