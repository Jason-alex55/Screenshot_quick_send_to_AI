// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "backgroundfill.h"
#include "ocrtypes.h"
#include "textanalysis.h"

#include <QColor>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QString>
#include <QVector>

namespace translate {

// One renderable OCR line. It is the unit the overlay updates: source text,
// translation, boxes, background, font size estimate, alignment and state.
struct RenderLine
{
    int lineId{ -1 };
    QString source;
    QString translation;
    QRect box;   // OCR box in screenshot pixels
    QRect ink;   // tight box around the glyph pixels (falls back to box)
    QRect patch; // area covered when showing the translation (image px)
    BackgroundFill background;
    QColor textColor{ Qt::black };
    qreal fontSizePx{ 14.0 }; // estimated original font size, image pixels
    Qt::Alignment alignment{ Qt::AlignLeft };
    bool hasTranslation{ false };
    bool translatePending{ false }; // planned for translation but not done yet
    bool lowConfidence{ false };
    qreal confidence{ 0.0 };
};

struct RenderModel
{
    QImage original; // never modified; translations are painted on top
    QSize imageSize;
    QVector<RenderLine> lines;
    QHash<int, int> byLineId;
    int translated{ 0 };
    qint64 layoutMs{ 0 };

    bool isValid() const { return !original.isNull(); }
    bool anyTranslated() const { return translated > 0; }
};

// Builds the layered model: every OCR line gets its patch, background fill,
// estimated font size and alignment. `translations` maps line_id to translated
// text; missing entries just stay untranslated (the original shows through).
RenderModel buildRenderModel(const QImage& original,
                             const OcrResult& ocr,
                             const QHash<int, QString>& translations = {});

// Applies one-line translations (line id -> text) to an existing model without
// redoing the background sampling: the expensive part (ring sampling) depends
// only on the picture.
void applyTranslations(RenderModel* model,
                       const QHash<int, QString>& translations);

// Splits a paragraph translation back into one piece per rendered line.
// Tokens are laid out to follow each line's original ink width: Latin text
// splits at words, CJK text at characters, and closing punctuation never
// starts a line. Lines left over when the translation is shorter come back
// empty (the patch is still cleared so no old text shows through).
QStringList splitTranslationAcrossLines(const QString& translated,
                                        const QVector<RenderLine>& lines,
                                        Language targetLanguage);

// Applies paragraph-level translations: `plan` groups consecutive lines of a
// paragraph, `groupTranslations` maps groupId -> translated paragraph. The
// paragraph text is split across its lines with splitTranslationAcrossLines
// and every translated line is laid out to keep its original start/end x.
// Returns the resulting per-line map (lineId -> text) as well.
QHash<int, QString> applyGroupTranslations(RenderModel* model,
                                           const QVector<TranslateItem>& plan,
                                           const QHash<int, QString>& groupTranslations,
                                           Language targetLanguage);

// Paints the picture and, when `showTranslation` is true, every translated
// line: patch background, then vector text (never rasterised into the model).
// `target` is where the whole picture maps in painter coordinates; only pixels
// inside `clip` (painter coords) are touched.
void paintTranslated(QPainter* painter,
                     const RenderModel& model,
                     const QRectF& target,
                     bool showTranslation);

// Paints only the patches and translated text over a picture the caller has
// already drawn at `target` (image pixels -> painter coordinates). Lines whose
// patch does not intersect `visibleImage` (image pixels; empty = everything)
// are skipped, so a zoomed-in view only lays out what is on screen.
void paintTranslationOverlay(QPainter* painter,
                             const RenderModel& model,
                             const QRectF& target,
                             const QRect& visibleImage = QRect());

// Flattens the translated view into a new full-resolution image (original copy
// + patches + text). The original image in the model is untouched.
QImage composeTranslated(const RenderModel& model, bool showTranslation);

// Plain text (all translations in reading order, one per line) for copying.
QString translatedPlainText(const RenderModel& model);

// The layout chosen for a translated line: the text keeps the original line's
// start and end x (the width of the ink box). The font size shrinks when the
// translation is too wide at the original size, then the letter spacing is
// adjusted so the line fills the same width as the original text.
struct FittedText
{
    int pixelSize{ 0 };
    qreal letterSpacing{ 0.0 }; // extra tracking per gap, in target units
    QRectF bounds;              // the logical line box (original start x and width)
    QRectF glyphs;              // tight box around the glyph ink actually drawn
    QPointF baseline;           // where drawText places the baseline origin
    bool fits{ false };         // glyphs stay inside the original line box
};
FittedText fitTranslationText(const RenderLine& line,
                              const QRectF& patchTarget,
                              qreal scale);

// Chooses a readable text colour given the fill behind it. Keeps the original
// colour when contrast is acceptable, otherwise black or white.
QColor readableTextColor(const QColor& wanted, const QColor& background);

} // namespace translate
