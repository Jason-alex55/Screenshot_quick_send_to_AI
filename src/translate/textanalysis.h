// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "ocrtypes.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QHash>
#include <QVector>

namespace translate {

// ---- language --------------------------------------------------------------

enum class Language
{
    Unknown,
    Chinese,
    English,
    Japanese
};

// Language of a piece of text from its script. Hiragana or katakana anywhere
// makes it Japanese; otherwise CJK ideographs make it Chinese; otherwise Latin
// letters make it English. Mixed text returns the dominant language.
Language detectLanguage(const QString& text);
QString languageCode(Language language); // "zh" / "en" / "ja" / ""
Language languageFromCode(const QString& code);

// ---- directions ------------------------------------------------------------

// The four supported directions. Kept as string ids ("zh-en" ...) so they can
// live in the config, the cache key and the model directory name.
enum class Direction
{
    None,
    ZhEn,
    EnZh,
    ZhJa,
    JaZh
};

QString directionId(Direction direction);
Direction directionFromId(const QString& id);
Language sourceLanguage(Direction direction);
Language targetLanguage(Direction direction);
QVector<Direction> allDirections();

// Picks a direction for the text when the user left the choice on "automatic".
// Chinese -> English (the common case on this side of the tool), Japanese ->
// Chinese, English -> Chinese. Empty text gives Direction::None.
Direction autoDirection(const QString& text);

// ---- reading order ---------------------------------------------------------

// Sorts the raw boxes into reading order and gives each line its line_id,
// block_id and paragraph_id. Rows are formed by vertical overlap, sorted top to
// bottom and left to right; a block is a run of adjacent rows that share a
// column span (a paragraph of body text or the items of one menu); paragraphs
// group blocks that sit right above each other at the same left edge (a whole
// article, used to translate with context).
void organizeReadingOrder(QVector<OcrLine>* lines);

// One translation unit. Consecutive lines of the same language inside one
// paragraph are joined into a single unit so the model sees whole sentences
// and keeps cross-line context; single lines stay units of their own.
struct TranslateItem
{
    int groupId{ -1 };       // key used in the translate request / result maps
    QVector<int> lineIds;    // OCR line ids covered by this unit, in order
    QString source;          // text actually sent to the model
    QString separator;       // what was inserted between lines (" " or "")
    Language language{ Language::Unknown };
    bool translate{ true };  // false = already in the target language, keep as-is
};

// Decides per paragraph whether it needs translating in `direction`: lines
// already in the target language are left alone (a Chinese UI with English
// button labels translated zh->en should not mangle the labels). Result order
// follows reading order; `groupId` indexes the returned vector.
// `kanjiIsJapanese` is set when the direction was resolved automatically to
// ja->zh from kana elsewhere in the capture: kanji-only Japanese labels
// ("設定", "検索") are then translated instead of being mistaken for Chinese.
// When `inkBoxes` (line id -> tight glyph box from the render model) is
// provided, wrapped-line detection measures the gap between glyph boxes, which
// is independent of how much padding the OCR detector box happens to carry.
QVector<TranslateItem> planTranslation(const QVector<OcrLine>& lines,
                                       Direction direction,
                                       bool kanjiIsJapanese = false,
                                       const QHash<int, QRect>& inkBoxes = {});

// Splits a paragraph into sentences before it reaches the translation
// model. Some OPUS-MT models (en->zh) stop right after the first sentence of
// a multi-sentence input and silently drop the rest, so each sentence is
// translated on its own. Abbreviations ("Dr.", "e.g."), initials, decimals
// and ellipses do not start a new sentence; CJK terminators (。！？…) always do.
QStringList splitSentences(const QString& text);

} // namespace translate
