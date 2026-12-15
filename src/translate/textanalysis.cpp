// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "textanalysis.h"

#include <QSet>

#include <algorithm>
#include <cmath>

namespace translate {

QString OcrResult::plainText() const
{
    QStringList parts;
    parts.reserve(lines.size());
    for (const OcrLine& line : lines) {
        parts.append(line.text);
    }
    return parts.join(QLatin1Char('\n'));
}

QJsonObject OcrResult::toJson() const
{
    QJsonArray array;
    for (const OcrLine& line : lines) {
        array.append(line.toJson());
    }
    QJsonObject object;
    object.insert(QStringLiteral("ok"), ok);
    object.insert(QStringLiteral("error"), error);
    object.insert(QStringLiteral("image_size"),
                  QJsonArray{ imageSize.width(), imageSize.height() });
    object.insert(QStringLiteral("lines"), array);
    return object;
}

int OcrResult::lowConfidenceCount() const
{
    int count = 0;
    for (const OcrLine& line : lines) {
        if (line.confidence < 0.6) {
            ++count;
        }
    }
    return count;
}

namespace {

bool isCjkIdeograph(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF) ||
           (u >= 0xF900 && u <= 0xFAFF);
}

bool isKana(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x3040 && u <= 0x309F) || (u >= 0x30A0 && u <= 0x30FF);
}

bool isLatinLetter(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') ||
           (u >= 0x00C0 && u <= 0x024F);
}

// Vertical overlap of two boxes, in pixels.
int verticalOverlap(const QRect& a, const QRect& b)
{
    return qMax(0, qMin(a.bottom(), b.bottom()) - qMax(a.top(), b.top()) + 1);
}

int horizontalOverlap(const QRect& a, const QRect& b)
{
    return qMax(0, qMin(a.right(), b.right()) - qMax(a.left(), b.left()) + 1);
}

int horizontalGap(const QRect& a, const QRect& b)
{
    if (a.right() < b.left()) {
        return b.left() - a.right();
    }
    if (b.right() < a.left()) {
        return a.left() - b.right();
    }
    return 0;
}

} // namespace

Language detectLanguage(const QString& text)
{
    int kana = 0;
    int cjk = 0;
    int latin = 0;
    for (QChar c : text) {
        if (isKana(c)) {
            ++kana;
        } else if (isCjkIdeograph(c)) {
            ++cjk;
        } else if (isLatinLetter(c)) {
            ++latin;
        }
    }
    // Kana is decisive: Chinese does not use it, and a Japanese line with a long
    // kanji compound is still Japanese.
    if (kana > 0 && kana * 6 >= cjk) {
        return Language::Japanese;
    }
    if (cjk > 0 && cjk >= latin) {
        return Language::Chinese;
    }
    if (latin > 0) {
        return Language::English;
    }
    if (cjk > 0) {
        return Language::Chinese;
    }
    return Language::Unknown;
}

QString languageCode(Language language)
{
    switch (language) {
        case Language::Chinese:
            return QStringLiteral("zh");
        case Language::English:
            return QStringLiteral("en");
        case Language::Japanese:
            return QStringLiteral("ja");
        default:
            return QString();
    }
}

Language languageFromCode(const QString& code)
{
    if (code == QStringLiteral("zh")) {
        return Language::Chinese;
    }
    if (code == QStringLiteral("en")) {
        return Language::English;
    }
    if (code == QStringLiteral("ja")) {
        return Language::Japanese;
    }
    return Language::Unknown;
}

QString directionId(Direction direction)
{
    switch (direction) {
        case Direction::ZhEn:
            return QStringLiteral("zh-en");
        case Direction::EnZh:
            return QStringLiteral("en-zh");
        case Direction::ZhJa:
            return QStringLiteral("zh-ja");
        case Direction::JaZh:
            return QStringLiteral("ja-zh");
        default:
            return QString();
    }
}

Direction directionFromId(const QString& id)
{
    if (id == QStringLiteral("zh-en")) {
        return Direction::ZhEn;
    }
    if (id == QStringLiteral("en-zh")) {
        return Direction::EnZh;
    }
    if (id == QStringLiteral("zh-ja")) {
        return Direction::ZhJa;
    }
    if (id == QStringLiteral("ja-zh")) {
        return Direction::JaZh;
    }
    return Direction::None;
}

Language sourceLanguage(Direction direction)
{
    switch (direction) {
        case Direction::ZhEn:
        case Direction::ZhJa:
            return Language::Chinese;
        case Direction::EnZh:
            return Language::English;
        case Direction::JaZh:
            return Language::Japanese;
        default:
            return Language::Unknown;
    }
}

Language targetLanguage(Direction direction)
{
    switch (direction) {
        case Direction::ZhEn:
            return Language::English;
        case Direction::EnZh:
        case Direction::JaZh:
            return Language::Chinese;
        case Direction::ZhJa:
            return Language::Japanese;
        default:
            return Language::Unknown;
    }
}

QVector<Direction> allDirections()
{
    return { Direction::ZhEn, Direction::EnZh, Direction::ZhJa, Direction::JaZh };
}

Direction autoDirection(const QString& text)
{
    switch (detectLanguage(text)) {
        case Language::Chinese:
            return Direction::ZhEn;
        case Language::English:
            return Direction::EnZh;
        case Language::Japanese:
            return Direction::JaZh;
        default:
            return Direction::None;
    }
}

void organizeReadingOrder(QVector<OcrLine>* lines)
{
    if (lines == nullptr) {
        return;
    }
    // Drop boxes with nothing in them first: they would otherwise occupy row
    // slots and line ids.
    lines->erase(std::remove_if(lines->begin(),
                                lines->end(),
                                [](const OcrLine& line) {
                                    return line.text.trimmed().isEmpty() ||
                                           line.box.isEmpty();
                                }),
                 lines->end());
    if (lines->isEmpty()) {
        return;
    }

    // --- rows: lines whose vertical extent overlaps most of the shorter box
    struct Row
    {
        QVector<int> members;
        qreal centre{ 0 };
        int height{ 0 };
    };
    QVector<int> order(lines->size());
    for (int i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        const QRect& ra = lines->at(a).box;
        const QRect& rb = lines->at(b).box;
        if (ra.center().y() != rb.center().y()) {
            return ra.center().y() < rb.center().y();
        }
        return ra.left() < rb.left();
    });

    QVector<Row> rows;
    for (int index : order) {
        const QRect& box = lines->at(index).box;
        bool placed = false;
        // Look at the last two rows: a tall heading next to a short line can
        // land between two rows that belong together.
        for (int back = 1; back <= 2 && back <= rows.size() && !placed; ++back) {
            Row& row = rows[rows.size() - back];
            const int overlap = verticalOverlap(box,
                                                QRect(0,
                                                      int(row.centre - row.height / 2),
                                                      1,
                                                      row.height));
            const int shorter = qMax(1, qMin(box.height(), row.height));
            if (overlap >= 0.5 * shorter) {
                row.members.append(index);
                row.centre = (row.centre * (row.members.size() - 1) +
                              box.center().y()) /
                             row.members.size();
                row.height = qMax(row.height, box.height());
                placed = true;
            }
        }
        if (!placed) {
            Row row;
            row.members.append(index);
            row.centre = box.center().y();
            row.height = box.height();
            rows.append(row);
        }
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        return a.centre < b.centre;
    });

    // --- flatten in reading order, assign line ids
    QVector<int> ordered;
    ordered.reserve(lines->size());
    for (Row& row : rows) {
        std::sort(row.members.begin(), row.members.end(), [&](int a, int b) {
            return lines->at(a).box.left() < lines->at(b).box.left();
        });
        for (int index : row.members) {
            ordered.append(index);
        }
    }
    QVector<OcrLine> sorted;
    sorted.reserve(ordered.size());
    for (int i = 0; i < ordered.size(); ++i) {
        OcrLine line = lines->at(ordered[i]);
        line.lineId = i;
        sorted.append(line);
    }
    *lines = sorted;

    // --- blocks: a line belongs to the block of a line on the row above when
    // they overlap horizontally or sit within a character height of each other.
    // This keeps a paragraph together and keeps a left menu apart from a right
    // content column, which the upward growth of a list benefits from.
    int nextBlock = 0;
    QVector<int> rowStart; // index into *lines of each row's first line
    {
        int at = 0;
        for (const Row& row : rows) {
            rowStart.append(at);
            at += row.members.size();
        }
    }
    for (int r = 0; r < rows.size(); ++r) {
        const int begin = rowStart[r];
        const int end = begin + rows[r].members.size();
        for (int i = begin; i < end; ++i) {
            OcrLine& line = (*lines)[i];
            int inherited = -1;
            if (r > 0) {
                const int prevBegin = rowStart[r - 1];
                const int prevEnd = prevBegin + rows[r - 1].members.size();
                for (int j = prevBegin; j < prevEnd; ++j) {
                    const OcrLine& above = (*lines)[j];
                    const int vGap =
                      qMax(0, line.box.top() - above.box.bottom() - 1);
                    const int h = qMax(line.box.height(), above.box.height());
                    // 2.2 line heights: the vertical gap between the boxes of
                    // two consecutive body rows is easily 1.5-2x the glyph box
                    // (box padding included), while two columns side by side
                    // have no horizontal overlap and stay separate.
                    if (vGap > int(2.2 * h)) {
                        continue;
                    }
                    const int overlap = horizontalOverlap(line.box, above.box);
                    const int gap = horizontalGap(line.box, above.box);
                    if (overlap > 0.25 * qMin(line.box.width(), above.box.width()) ||
                        gap <= int(0.9 * h)) {
                        inherited = above.blockId;
                        break;
                    }
                }
            }
            line.blockId = inherited >= 0 ? inherited : nextBlock++;
        }
    }

    // --- paragraphs: consecutive blocks stacked at the same column
    QVector<int> blockOrder;
    for (int i = 0; i < lines->size(); ++i) {
        if (!blockOrder.contains((*lines)[i].blockId)) {
            blockOrder.append((*lines)[i].blockId);
        }
    }
    auto blockRect = [&](int blockId) {
        QRect rect;
        for (const OcrLine& line : *lines) {
            if (line.blockId == blockId) {
                rect = rect.isNull() ? line.box : rect.united(line.box);
            }
        }
        return rect;
    };
    QHash<int, int> blockParagraph;
    int nextParagraph = 0;
    for (int blockId : blockOrder) {
        const QRect rect = blockRect(blockId);
        int inherited = -1;
        for (int other : blockOrder) {
            if (other >= blockId || !blockParagraph.contains(other)) {
                continue;
            }
            const QRect above = blockRect(other);
            if (above.bottom() >= rect.top()) {
                continue;
            }
            const int vGap = rect.top() - above.bottom() - 1;
            const int h = qMax(12, qMin(rect.height(), above.height()));
            const int overlap = horizontalOverlap(rect, above);
            if (vGap <= int(1.8 * h) &&
                overlap >= 0.4 * qMin(rect.width(), above.width())) {
                inherited = blockParagraph.value(other);
                break;
            }
        }
        int paragraph = inherited >= 0 ? inherited : nextParagraph++;
        if (inherited < 0) {
            // The first block of a new paragraph keeps its own id.
        }
        blockParagraph.insert(blockId, paragraph);
        for (OcrLine& line : *lines) {
            if (line.blockId == blockId) {
                line.paragraphId = paragraph;
            }
        }
    }
}

namespace {

bool isLatinAlnum(QChar c)
{
    return isLatinLetter(c) || (c.unicode() >= '0' && c.unicode() <= '9');
}

// Appends one wrapped line to the paragraph text sent to the model.
//  * Latin source: words are separated by a single space; a hyphen at the end
//    of a line before a lowercase word is a word break ("transla-" + "tion").
//  * CJK source: lines join directly; a space is only kept between two Latin
//    words/numbers (an English name wrapped across two Chinese lines).
void appendWrappedLine(QString* source, const QString& next, Language language)
{
    const QString add = next.trimmed();
    if (add.isEmpty()) {
        return;
    }
    if (language == Language::English) {
        if (!source->isEmpty()) {
            if (source->back() == QLatin1Char('-') && add.front().isLower()) {
                source->chop(1);
            } else {
                source->append(QLatin1Char(' '));
            }
        }
    } else if (!source->isEmpty()) {
        if (isLatinAlnum(source->back()) && isLatinAlnum(add.front())) {
            source->append(QLatin1Char(' '));
        }
    }
    source->append(add);
}

} // namespace

namespace {

bool isCjkSentenceEnd(QChar c)
{
    const ushort u = c.unicode();
    return u == 0x3002 || u == 0xFF01 || u == 0xFF1F || u == 0x2026 ||
           u == 0xFF61 || u == 0x203C;
}

bool isClosingPunct(QChar c)
{
    static const QString closers =
      QStringLiteral("\"')]}\u201d\u2019\u300d\u300f\u300b\u3011\uff09\uff3d");
    return closers.contains(c);
}

bool isOpeningQuote(QChar c)
{
    static const QString openers =
      QStringLiteral("\"'([{\u201c\u2018\u300c\u300e\u300a\u3010\uff08\uff3b");
    return openers.contains(c);
}

bool isCjkTextChar(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x3040 && u <= 0x30FF) || (u >= 0x4E00 && u <= 0x9FFF) ||
           (u >= 0x3400 && u <= 0x4DBF);
}

bool isAbbreviationToken(const QString& raw)
{
    const QString word = raw.trimmed().toLower();
    if (word.isEmpty()) {
        return false;
    }
    static const QSet<QString> known = {
        QStringLiteral("mr"),  QStringLiteral("mrs"), QStringLiteral("ms"),
        QStringLiteral("dr"),  QStringLiteral("prof"), QStringLiteral("sr"),
        QStringLiteral("jr"),  QStringLiteral("st"),  QStringLiteral("vs"),
        QStringLiteral("etc"), QStringLiteral("inc"), QStringLiteral("ltd"),
        QStringLiteral("co"),  QStringLiteral("corp"), QStringLiteral("dept"),
        QStringLiteral("fig"), QStringLiteral("no"),  QStringLiteral("vol"),
        QStringLiteral("pp"),  QStringLiteral("approx"), QStringLiteral("e.g"),
        QStringLiteral("i.e"), QStringLiteral("a.m"), QStringLiteral("p.m"),
        QStringLiteral("u.s"), QStringLiteral("u.k"), QStringLiteral("ph.d")
    };
    if (known.contains(word)) {
        return true;
    }
    QString letters = word;
    letters.remove(QLatin1Char('.'));
    if (letters.size() == 1 && letters.at(0).isLetter()) {
        return true; // an initial: "J."
    }
    if (word.contains(QLatin1Char('.'))) {
        bool allSingle = true;
        for (const QString& part : word.split(QLatin1Char('.'), Qt::SkipEmptyParts)) {
            if (part.size() != 1 || !part.at(0).isLetter()) {
                allSingle = false;
                break;
            }
        }
        if (allSingle) {
            return true; // dotted initials: "U.S", "e.g", "a.m"
        }
    }
    return false;
}

} // namespace

QStringList splitSentences(const QString& text)
{
    QStringList result;
    const QString source = text.trimmed();
    const int n = source.size();
    if (n == 0) {
        return result;
    }
    auto pushRange = [&](int from, int to) {
        while (from < to && source.at(from).isSpace()) {
            ++from;
        }
        while (to > from && source.at(to - 1).isSpace()) {
            --to;
        }
        if (to > from) {
            result.append(source.mid(from, to - from));
        }
    };
    int start = 0;
    int i = 0;
    while (i < n) {
        const QChar c = source.at(i);
        if (isCjkSentenceEnd(c)) {
            int end = i + 1;
            while (end < n &&
                   (isCjkSentenceEnd(source.at(end)) || isClosingPunct(source.at(end)))) {
                ++end;
            }
            pushRange(start, end);
            start = end;
            i = end;
            continue;
        }
        if (c == QLatin1Char('.') || c == QLatin1Char('!') || c == QLatin1Char('?')) {
            int end = i;
            while (end < n && (source.at(end) == QLatin1Char('.') ||
                               source.at(end) == QLatin1Char('!') ||
                               source.at(end) == QLatin1Char('?'))) {
                ++end;
            }
            int afterClosers = end;
            while (afterClosers < n && isClosingPunct(source.at(afterClosers))) {
                ++afterClosers;
            }
            // A boundary needs whitespace (or CJK / end of text) after the
            // terminator and any closing quote; "3.14" and "Hello.World" stay
            // in one sentence.
            bool boundary = afterClosers >= n || source.at(afterClosers).isSpace() ||
                            isCjkSentenceEnd(source.at(afterClosers)) ||
                            isCjkTextChar(source.at(afterClosers));
            const bool singlePeriod = c == QLatin1Char('.') && end == i + 1;
            if (boundary && singlePeriod) {
                int tokenStart = i;
                while (tokenStart > start &&
                       (source.at(tokenStart - 1).isLetter() ||
                        source.at(tokenStart - 1) == QLatin1Char('.'))) {
                    --tokenStart;
                }
                if (isAbbreviationToken(source.mid(tokenStart, i - tokenStart))) {
                    boundary = false;
                }
            }
            if (boundary && singlePeriod && afterClosers < n) {
                int k = afterClosers;
                while (k < n && source.at(k).isSpace()) {
                    ++k;
                }
                if (k < n && source.at(k).isLower()) {
                    boundary = false; // "e.g. something", "etc. and"
                } else if (k < n && !source.at(k).isLetterOrNumber() &&
                           !isOpeningQuote(source.at(k)) && !isCjkTextChar(source.at(k)) &&
                           !isCjkSentenceEnd(source.at(k))) {
                    boundary = false; // ". . ." or "? --" kept with next? rare
                }
            }
            if (boundary) {
                // Closing quotes belong to the sentence that just ended.
                pushRange(start, afterClosers);
                start = afterClosers;
                i = afterClosers;
                continue;
            }
            i = end;
            continue;
        }
        ++i;
    }
    pushRange(start, n);
    return result;
}

QVector<TranslateItem> planTranslation(const QVector<OcrLine>& lines,
                                       Direction direction,
                                       bool kanjiIsJapanese,
                                       const QHash<int, QRect>& inkBoxes)
{
    QVector<TranslateItem> items;
    items.reserve(lines.size());
    const Language source = sourceLanguage(direction);
    // Last translatable line seen, or nullptr when the previous line was not a
    // candidate (mixed language / punctuation only), which ends a unit.
    const OcrLine* previous = nullptr;

    for (const OcrLine& line : lines) {
        Language language = detectLanguage(line.text);
        // Japanese screens have kanji-only labels ("設定", "保存", "検索") that
        // no script test can tell from Chinese. When the capture already
        // resolved to Japanese (kana present elsewhere) these belong to the
        // source language, not to the "already in the target language" bucket.
        if (kanjiIsJapanese && direction == Direction::JaZh &&
            language == Language::Chinese) {
            language = Language::Japanese;
        }
        // Only lines in the direction's source language are sent to the model.
        // In a mixed screenshot (Chinese UI with English button labels):
        //  * zh->en leaves the English labels as they are, and
        //  * ja->zh must not feed English labels to the Japanese-Chinese model
        //    either (they would come back as noise).
        // Lines with no letters (numbers, punctuation) stay untouched too.
        const bool translate = direction != Direction::None &&
                               language == source &&
                               !line.text.trimmed().isEmpty();
        if (!translate) {
            TranslateItem item;
            item.groupId = int(items.size());
            item.lineIds.append(line.lineId);
            item.source = line.text.trimmed();
            item.language = language;
            item.translate = false;
            items.append(item);
            previous = nullptr;
            continue;
        }

        bool merged = false;
        if (previous != nullptr && !items.isEmpty()) {
            TranslateItem& last = items.last();
            const bool sameParagraph = previous->paragraphId >= 0 &&
                                       line.paragraphId == previous->paragraphId;
            const bool below = line.box.center().y() > previous->box.center().y();
            const int vGap = line.box.top() - previous->box.bottom() - 1;
            const int h = qMax(1, qMax(line.box.height(), previous->box.height()));
            // Wrapped lines: glyph boxes sit close (the gap is normally well
            // under one glyph height), while separate controls / list rows
            // leave at least one and a half glyph heights. Prefer the real ink
            // boxes from the render model; the OCR detector box carries an
            // unpredictable padding (a 30 px English line got a 48 px box, a
            // 24 px Chinese line a 27 px box), so fall back to a tighter box
            // ratio only when ink boxes are not available.
            const QRect previousInk = inkBoxes.value(previous->lineId);
            const QRect currentInk = inkBoxes.value(line.lineId);
            bool close = false;
            if (!previousInk.isNull() && !currentInk.isNull()) {
                const int inkGap = currentInk.top() - previousInk.bottom() - 1;
                const int inkHeight =
                  qMax(1, qMax(currentInk.height(), previousInk.height()));
                close = inkGap <= int(1.1 * inkHeight);
            } else {
                close = vGap <= int(0.35 * h);
            }
            const bool sameColumn =
              horizontalOverlap(line.box, previous->box) > 0 ||
              horizontalGap(line.box, previous->box) <= int(0.9 * h);
            if (last.translate && last.language == language && sameParagraph &&
                below && close && sameColumn) {
                const int before = int(last.source.size());
                appendWrappedLine(&last.source, line.text, language);
                const int inserted =
                  int(last.source.size()) - before - int(line.text.trimmed().size());
                if (inserted > 0 && last.separator.isEmpty()) {
                    last.separator = QStringLiteral(" ");
                }
                last.lineIds.append(line.lineId);
                previous = &line;
                merged = true;
            }
        }
        if (!merged) {
            TranslateItem item;
            item.groupId = int(items.size());
            item.lineIds.append(line.lineId);
            item.source = line.text.trimmed();
            item.language = language;
            item.translate = true;
            items.append(item);
            previous = &line;
        }
    }
    return items;
}

} // namespace translate
