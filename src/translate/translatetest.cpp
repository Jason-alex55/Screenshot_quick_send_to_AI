// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "translatetest.h"

#include "backgroundfill.h"
#include "deepseekengine.h"
#include "mtengine.h"
#include "ocrengine.h"
#include "textanalysis.h"
#include "translationlayout.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFont>
#include <QFontDatabase>
#include <QLinearGradient>
#include <QPainter>
#include <QRandomGenerator>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>

#include <cmath>
#include <functional>
#include <memory>

namespace translate {

namespace {

struct TestLog
{
    QStringList* report;
    int failures{ 0 };
    int total{ 0 };

    void check(const QString& name, bool ok, const QString& detail = QString())
    {
        ++total;
        if (!ok) {
            ++failures;
        }
        report->append(QStringLiteral("%1 %2%3")
                         .arg(ok ? QStringLiteral("OK  ") : QStringLiteral("FAIL"))
                         .arg(name)
                         .arg(detail.isEmpty() ? QString() : QStringLiteral("  [") + detail + QStringLiteral("]")));
    }

    void note(const QString& text) { report->append(QStringLiteral("# ") + text); }
};

QString normalize(const QString& text)
{
    QString out;
    for (QChar c : text) {
        if (!c.isSpace()) {
            out += c;
        }
    }
    return out;
}

QFont uiFont(qreal pixelSize, bool bold = false)
{
    QFont font;
    font.setFamilies({ QStringLiteral("Microsoft YaHei UI"),
                       QStringLiteral("Yu Gothic UI"),
                       QStringLiteral("Segoe UI") });
    font.setPixelSize(qRound(pixelSize));
    font.setBold(bold);
    return font;
}

// Renders a synthetic screenshot with known strings at known places. Returns
// the image; `anchors` receives the layout rectangles in image pixels.
QImage makeTextImage(const QSize& size,
                     const QColor& background,
                     const QColor& ink,
                     const QList<QPair<QString, QPoint>>& items,
                     qreal fontPx)
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(background);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.setFont(uiFont(fontPx));
    painter.setPen(ink);
    for (const auto& item : items) {
        painter.drawText(item.second, item.first);
    }
    painter.end();
    return image;
}

bool containsNormalized(const QString& haystack, const QString& needle)
{
    auto norm = [](const QString& s) {
        QString out;
        for (QChar c : s) {
            if (!c.isSpace()) {
                out += c;
            }
        }
        return out;
    };
    return norm(haystack).contains(norm(needle));
}

} // namespace

QString testModelsRootDir()
{
    const QByteArray env = qgetenv("AISHOT_MODELS_DIR");
    if (!env.isEmpty()) {
        return QString::fromLocal8Bit(env);
    }
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
      .filePath(QStringLiteral("models"));
}

int runOcrSelfTest(QStringList* reportOut)
{
    QStringList report;
    TestLog log{ &report };

    const QString modelsRoot = testModelsRootDir();
    const QString dir = resolveOcrModelDir(modelsRoot);

    OcrEngine engine;
    QString error;
    QElapsedTimer loadClock;
    loadClock.start();
    const bool loaded = engine.load(dir, 0, &error);
    log.check(QStringLiteral("OCR engine loads models from %1").arg(QDir::toNativeSeparators(dir)),
              loaded,
              loaded ? QStringLiteral("took %1 ms").arg(loadClock.elapsed()) : error);

    if (loaded) {
        // --- 1. light background, Chinese + English + Japanese ---------------
        {
            const QImage image = makeTextImage(
              QSize(900, 360), Qt::white, QColor(24, 24, 28),
              { { QStringLiteral("设置"), QPoint(40, 60) },
                { QStringLiteral("Open Settings"), QPoint(420, 60) },
                { QStringLiteral("保存"), QPoint(40, 160) },
                { QStringLiteral("設定を開く"), QPoint(420, 160) },
                { QStringLiteral("今天天气很好"), QPoint(40, 260) } },
              32.0);
            const OcrResult result = engine.recognize(image);
            const QString all = result.plainText();
            log.check(QStringLiteral("light page: OCR succeeds"), result.ok, result.error);
            log.check(QStringLiteral("light page: Chinese text"), containsNormalized(all, QStringLiteral("设置")) ||
                                                                  containsNormalized(all, QStringLiteral("保存")),
                      all.simplified());
            log.check(QStringLiteral("light page: English text"), containsNormalized(all, QStringLiteral("Open Settings")), all.simplified());
            log.check(QStringLiteral("light page: Japanese text"), containsNormalized(all, QStringLiteral("設定を開く")), all.simplified());
            log.check(QStringLiteral("light page: 4-5 lines with reading order"), result.lines.size() >= 4 && result.lines.size() <= 8,
                      QStringLiteral("%1 lines").arg(result.lines.size()));
            bool orderOk = true;
            for (int i = 0; i < result.lines.size(); ++i) {
                if (result.lines[i].lineId != i) {
                    orderOk = false;
                }
                for (int j = i + 1; j < result.lines.size(); ++j) {
                    if (result.lines[j].box.top() + 8 < result.lines[i].box.top()) {
                        orderOk = false;
                    }
                }
            }
            log.check(QStringLiteral("light page: line ids are reading order"), orderOk);
            log.check(QStringLiteral("light page: boxes near the drawn text"),
                      result.lines.size() >= 4 && result.lines[0].box.top() >= 10 &&
                        result.lines[0].box.top() <= 100 && result.lines[0].box.left() <= 70,
                      result.lines.isEmpty() ? QStringLiteral("no lines")
                                             : QStringLiteral("first box %1,%2 %3x%4")
                                                 .arg(result.lines[0].box.x())
                                                 .arg(result.lines[0].box.y())
                                                 .arg(result.lines[0].box.width())
                                                 .arg(result.lines[0].box.height()));
            log.check(QStringLiteral("light page: confidence is sane"),
                      !result.lines.isEmpty() && result.lines[0].confidence > 0.7,
                      result.lines.isEmpty() ? QString() : QString::number(result.lines[0].confidence, 'f', 3));
            log.check(QStringLiteral("light page: JSON contract"),
                      result.toJson().contains(QStringLiteral("lines")) && result.lines[0].toJson().contains(QStringLiteral("box")) &&
                        result.lines[0].toJson().value(QStringLiteral("box")).toArray().size() == 4);
            log.note(QStringLiteral("light page: %1 lines, %2 ms (prep %3 det %4 rec %5, upscale %6)")
                       .arg(result.lines.size())
                       .arg(result.ocrMs)
                       .arg(result.preprocessMs)
                       .arg(result.detectMs)
                       .arg(result.recognizeMs)
                       .arg(result.upscale, 0, 'f', 2));
            image.save(QDir::tempPath() + QStringLiteral("/aishot-ocr-light.png"));
        }

        // --- 2. dark theme ----------------------------------------------------
        {
            const QImage image = makeTextImage(
              QSize(800, 300), QColor(30, 32, 38), QColor(235, 236, 240),
              { { QStringLiteral("账户设置"), QPoint(40, 70) },
                { QStringLiteral("Save changes"), QPoint(40, 170) } },
              30.0);
            const OcrResult result = engine.recognize(image);
            const QString all = result.plainText();
            log.check(QStringLiteral("dark page: OCR succeeds"), result.ok, result.error);
            log.check(QStringLiteral("dark page: reads white-on-dark text"),
                      containsNormalized(all, QStringLiteral("账户设置")) && containsNormalized(all, QStringLiteral("Save changes")),
                      all.simplified());
            log.check(QStringLiteral("dark page: confidence"), !result.lines.isEmpty() && result.lines[0].confidence > 0.6,
                      result.lines.isEmpty() ? QString() : QString::number(result.lines[0].confidence, 'f', 3));
        }

        // --- 3. small selection is upscaled ------------------------------------
        {
            const QImage image = makeTextImage(
              QSize(280, 96), QColor(250, 250, 250), QColor(20, 20, 20),
              { { QStringLiteral("保存"), QPoint(30, 50) } }, 18.0);
            const OcrResult result = engine.recognize(image);
            log.check(QStringLiteral("small selection: upscaled for OCR"),
                      result.ok && result.upscale > 1.5,
                      QStringLiteral("scale %1").arg(result.upscale, 0, 'f', 2));
            log.check(QStringLiteral("small selection: text read"),
                      result.ok && containsNormalized(result.plainText(), QStringLiteral("保存")),
                      result.plainText().simplified());
        }

        // --- 4. blank image is not an error ------------------------------------
        {
            QImage blank(640, 320, QImage::Format_RGB32);
            blank.fill(Qt::white);
            const OcrResult result = engine.recognize(blank);
            log.check(QStringLiteral("blank image: ok with no lines"),
                      result.ok && result.lines.isEmpty(),
                      QStringLiteral("ok=%1 lines=%2").arg(result.ok).arg(result.lines.size()));
        }
    }

    *reportOut = report;
    return log.failures;
}

int runTranslateSelfTest(QStringList* reportOut)
{
    QStringList report;
    TestLog log{ &report };

    // ---- text analysis ------------------------------------------------------
    log.check(QStringLiteral("detects Chinese"), detectLanguage(QStringLiteral("设置")) == Language::Chinese);
    log.check(QStringLiteral("detects English"), detectLanguage(QStringLiteral("Open Settings")) == Language::English);
    log.check(QStringLiteral("detects Japanese with kana"),
              detectLanguage(QStringLiteral("設定を開く")) == Language::Japanese);
    log.check(QStringLiteral("direction ids round-trip"),
              directionFromId(directionId(Direction::ZhJa)) == Direction::ZhJa &&
                directionId(Direction::JaZh) == QStringLiteral("ja-zh"));
    log.check(QStringLiteral("automatic direction per script"),
              autoDirection(QStringLiteral("保存")) == Direction::ZhEn &&
                autoDirection(QStringLiteral("Save")) == Direction::EnZh &&
                autoDirection(QStringLiteral("保存する")) == Direction::JaZh);

    // Sentences are split before the model sees them: en->zh drops later
    // sentences of a multi-sentence paragraph otherwise.
    {
        const QStringList three = splitSentences(QStringLiteral(
          "Do you mind being called a bad student? I mean, you know. As long as I get somewhere."));
        log.check(QStringLiteral("sentences: a three-sentence paragraph splits into three"),
                  three.size() == 3 &&
                    three.at(0) == QStringLiteral("Do you mind being called a bad student?") &&
                    three.at(1) == QStringLiteral("I mean, you know.") &&
                    three.at(2) == QStringLiteral("As long as I get somewhere."),
                  three.join(QStringLiteral(" | ")));
        const QStringList shortForms = splitSentences(QStringLiteral("Dr. Smith paid $3.50. He left."));
        log.check(QStringLiteral("sentences: abbreviations and decimals are not split points"),
                  shortForms.size() == 2 &&
                    shortForms.at(0) == QStringLiteral("Dr. Smith paid $3.50.") &&
                    shortForms.at(1) == QStringLiteral("He left."),
                  shortForms.join(QStringLiteral(" | ")));
        const QStringList cjk = splitSentences(QStringLiteral("你好。今天天气很好！我们去公园吧？"));
        log.check(QStringLiteral("sentences: CJK terminators split too"),
                  cjk.size() == 3 && cjk.at(0) == QStringLiteral("你好。") &&
                    cjk.at(2) == QStringLiteral("我们去公园吧？"),
                  cjk.join(QStringLiteral(" | ")));
    }

    // Mixed content: Chinese lines translate, English labels stay untouched.
    {
        QVector<OcrLine> lines(3);
        lines[0].text = QStringLiteral("请在设置中打开图绳");
        lines[0].lineId = 0;
        lines[1].text = QStringLiteral("Save");
        lines[1].lineId = 1;
        lines[2].text = QStringLiteral("12345");
        lines[2].lineId = 2;
        const QVector<TranslateItem> plan = planTranslation(lines, Direction::ZhEn);
        log.check(QStringLiteral("plan keeps lines already in the target language"),
                  plan.size() == 3 && plan[0].translate && !plan[1].translate &&
                    !plan[2].translate);
        const QVector<TranslateItem> jaPlan = planTranslation(lines, Direction::JaZh);
        log.check(QStringLiteral("ja->zh plan only sends Japanese lines"),
                  jaPlan[0].translate == false && jaPlan[1].translate == false &&
                    planTranslation({ lines[0] }, Direction::ZhEn)[0].translate);
    }

    // ---- reading order and blocks ------------------------------------------
    {
        QVector<OcrLine> lines;
        auto add = [&](const QString& text, int x, int y, int w, int h, qreal conf = 0.9) {
            OcrLine line;
            line.text = text;
            line.box = QRect(x, y, w, h);
            line.confidence = conf;
            lines.append(line);
        };
        // Two columns plus a second row in each, given out of order.
        add(QStringLiteral("Right row two"), 420, 110, 200, 28);
        add(QStringLiteral("Left row two"), 40, 110, 180, 24);
        add(QStringLiteral("Right row one"), 420, 40, 200, 28);
        add(QStringLiteral("Left row one"), 40, 40, 180, 24);
        organizeReadingOrder(&lines);
        log.check(QStringLiteral("reading order: rows top-to-bottom, left-to-right"),
                  lines.size() == 4 && lines[0].text == QStringLiteral("Left row one") &&
                    lines[1].text == QStringLiteral("Right row one") &&
                    lines[2].text == QStringLiteral("Left row two") &&
                    lines[3].text == QStringLiteral("Right row two"),
                  lines.size() == 4 ? QStringLiteral("%1 | %2 | %3 | %4")
                                        .arg(lines[0].text, lines[1].text, lines[2].text, lines[3].text)
                                    : QString());
        log.check(QStringLiteral("line ids follow reading order"),
                  lines.size() == 4 && lines[0].lineId == 0 && lines[3].lineId == 3);
        log.check(QStringLiteral("blocks keep columns apart"),
                  lines.size() == 4 && lines[0].blockId != lines[1].blockId &&
                    lines[0].blockId == lines[2].blockId);
    }

    // ---- ring background sampling -----------------------------------------
    {
        const QColor bg(40, 44, 52);
        QImage solid(360, 140, QImage::Format_RGB32);
        solid.fill(bg);
        {
            QPainter p(&solid);
            p.setFont(uiFont(26));
            p.setPen(QColor(235, 236, 240));
            p.drawText(QRect(60, 45, 220, 40), Qt::AlignLeft, QStringLiteral("Settings"));
        }
        const QRect textBox(56, 42, 230, 46);
        const BackgroundFill fill = sampleRingBackground(solid, textBox, 5);
        const qreal deltaSolid = labDistance(rgbToLab(fill.solid), rgbToLab(bg));
        log.check(QStringLiteral("ring sampling: solid background is the median colour"),
                  fill.kind == BackgroundFill::Kind::Solid && fill.spread < 1.0 &&
                    deltaSolid < 1.0,
                  QStringLiteral("kind=%1 spread=%2 dE=%3 samples=%4")
                    .arg(fill.kind == BackgroundFill::Kind::Solid ? QStringLiteral("solid") : QStringLiteral("gradient"))
                    .arg(fill.spread, 0, 'f', 2)
                    .arg(deltaSolid, 0, 'f', 2)
                    .arg(fill.samples));
        const QColor ink = estimateTextColor(solid, textBox, fill.solid);
        log.check(QStringLiteral("ring sampling: text colour estimated from glyph cores"),
                  ink.red() > 200 && ink.green() > 200 && ink.blue() > 200,
                  QStringLiteral("%1,%2,%3").arg(ink.red()).arg(ink.green()).arg(ink.blue()));
        // The ring must not take pixels from inside the box: fill the inside
        // with bright red and the colour must stay the background's.
        QImage dirty = solid;
        {
            QPainter p(&dirty);
            p.fillRect(textBox, QColor(255, 0, 0));
        }
        const BackgroundFill dirtyFill = sampleRingBackground(dirty, textBox, 5);
        log.check(QStringLiteral("ring sampling: interior pixels never sampled"),
                  labDistance(rgbToLab(dirtyFill.solid), rgbToLab(bg)) < 1.0,
                  QStringLiteral("dE=%1").arg(labDistance(rgbToLab(dirtyFill.solid), rgbToLab(bg)), 0, 'f', 2));
    }
    {
        QImage gradient(480, 180, QImage::Format_RGB32);
        {
            QPainter p(&gradient);
            QLinearGradient g(0, 0, 0, 180);
            g.setColorAt(0.0, QColor(248, 250, 252));
            g.setColorAt(1.0, QColor(24, 64, 150));
            p.fillRect(gradient.rect(), g);
            p.setFont(uiFont(26));
            p.setPen(Qt::black);
            p.drawText(QRect(120, 70, 260, 40), Qt::AlignLeft, QStringLiteral("Gradient text"));
        }
        const QRect textBox(114, 66, 270, 48);
        const BackgroundFill fill = sampleRingBackground(gradient, textBox, 5);
        const qreal topL = rgbToLab(fill.topLeft).l;
        const qreal bottomL = rgbToLab(fill.bottomLeft).l;
        log.check(QStringLiteral("ring sampling: smooth gradient detected"),
                  fill.kind == BackgroundFill::Kind::Gradient && topL > bottomL + 6 &&
                    fill.spread > 3.0 && fill.spread < 26.0,
                  QStringLiteral("kind=%1 spread=%2 L(top)=%3 L(bottom)=%4")
                    .arg(fill.kind == BackgroundFill::Kind::Gradient ? QStringLiteral("gradient") : QStringLiteral("solid"))
                    .arg(fill.spread, 0, 'f', 1)
                    .arg(topL, 0, 'f', 1)
                    .arg(bottomL, 0, 'f', 1));
        BoxBackground box = analyzeBoxBackground(gradient, textBox, 2, 5);
        log.check(QStringLiteral("patch grows the box by the requested margin"),
                  box.patch == textBox.adjusted(-2, -2, 2, 2),
                  QStringLiteral("%1,%2 %3x%4").arg(box.patch.x()).arg(box.patch.y()).arg(box.patch.width()).arg(box.patch.height()));
    }
    {
        QImage noisy(400, 160, QImage::Format_RGB32);
        QRandomGenerator rng(1234);
        for (int y = 0; y < noisy.height(); ++y) {
            QRgb* row = reinterpret_cast<QRgb*>(noisy.scanLine(y));
            for (int x = 0; x < noisy.width(); ++x) {
                row[x] = qRgb(rng.bounded(256), rng.bounded(256), rng.bounded(256));
            }
        }
        const BackgroundFill fill = sampleRingBackground(noisy, QRect(120, 60, 140, 40), 5);
        log.check(QStringLiteral("ring sampling: busy picture falls back to median"),
                  fill.kind == BackgroundFill::Kind::Solid && fill.complex && fill.spread > 10.0,
                  QStringLiteral("spread=%1 complex=%2").arg(fill.spread, 0, 'f', 1).arg(fill.complex));
    }

    // ---- layout, render model, toggle ---------------------------------------
    {
        QImage page(640, 260, QImage::Format_RGB32);
        page.fill(Qt::white);
        {
            QPainter p(&page);
            p.setFont(uiFont(24));
            p.setPen(QColor(20, 20, 24));
            p.drawText(QRect(48, 32, 360, 36), Qt::AlignLeft, QStringLiteral("This is the original English text"));
            p.drawText(QRect(48, 110, 360, 36), Qt::AlignLeft, QStringLiteral("Short right aligned"));
            p.drawText(QRect(48, 180, 500, 36), Qt::AlignLeft, QStringLiteral("A long line that anchors the block width"));
        }
        OcrResult ocr;
        ocr.ok = true;
        ocr.imageSize = page.size();
        OcrLine a; a.text = QStringLiteral("This is the original English text"); a.box = QRect(44, 28, 370, 44); a.confidence = 0.95; a.lineId = 0; a.blockId = 0;
        OcrLine b; b.text = QStringLiteral("Short right aligned"); b.box = QRect(224, 106, 190, 44); b.confidence = 0.95; b.lineId = 1; b.blockId = 0;
        OcrLine c; c.text = QStringLiteral("A long line that anchors the block width"); c.box = QRect(44, 176, 504, 44); c.confidence = 0.4; c.lineId = 2; c.blockId = 1;
        ocr.lines = { a, b, c };
        QHash<int, QString> translations;
        translations.insert(0, QStringLiteral("这是一段比原文长得多的中文译文，用来测试自动换行、自动缩小字号，并且保证不会溢出到相邻的文字区域里去。" ));
        const RenderModel model = buildRenderModel(page, ocr, translations);
        log.check(QStringLiteral("layout: render model has one translated line"),
                  model.lines.size() == 3 && model.translated == 1 && model.lines[0].hasTranslation &&
                    !model.lines[1].hasTranslation,
                  QStringLiteral("translated=%1").arg(model.translated));
        log.check(QStringLiteral("layout: right-aligned line detected"),
                  model.lines[1].alignment == Qt::AlignRight,
                  QStringLiteral("alignment=%1").arg(int(model.lines[1].alignment)));
        log.check(QStringLiteral("layout: low confidence flagged"),
                  model.lines[2].lowConfidence && !model.lines[0].lowConfidence);
        log.check(QStringLiteral("layout: patch is ink + margin inside the picture"),
                  model.lines[0].patch.contains(model.lines[0].ink) &&
                    model.lines[0].patch.width() <= model.lines[0].ink.width() + 4 &&
                    model.lines[0].patch.left() >= 0,
                  QStringLiteral("ink %1,%2 %3x%4 patch %5,%6 %7x%8")
                    .arg(model.lines[0].ink.x()).arg(model.lines[0].ink.y())
                    .arg(model.lines[0].ink.width()).arg(model.lines[0].ink.height())
                    .arg(model.lines[0].patch.x()).arg(model.lines[0].patch.y())
                    .arg(model.lines[0].patch.width()).arg(model.lines[0].patch.height()));

        const QImage originalView = composeTranslated(model, false);
        log.check(QStringLiteral("toggle off: picture is pixel-identical to the original"),
                  originalView == page);
        const QImage translated = composeTranslated(model, true);
        log.check(QStringLiteral("toggle on: picture changes"), translated != page);
        QRect changed;
        for (int y = 0; y < translated.height(); ++y) {
            const QRgb* t = reinterpret_cast<const QRgb*>(translated.constScanLine(y));
            const QRgb* o = reinterpret_cast<const QRgb*>(page.constScanLine(y));
            for (int x = 0; x < translated.width(); ++x) {
                if (t[x] != o[x]) {
                    const QRect px(x, y, 1, 1);
                    changed = changed.isNull() ? px : changed.united(px);
                }
            }
        }
        log.check(QStringLiteral("translated text stays inside its patch"),
                  !changed.isNull() && model.lines[0].patch.adjusted(-1, -1, 1, 1).contains(changed),
                  QStringLiteral("changed %1,%2 %3x%4 vs patch %5,%6 %7x%8")
                    .arg(changed.x()).arg(changed.y()).arg(changed.width()).arg(changed.height())
                    .arg(model.lines[0].patch.x()).arg(model.lines[0].patch.y())
                    .arg(model.lines[0].patch.width()).arg(model.lines[0].patch.height()));
        log.check(QStringLiteral("translation text listed in reading order"),
                  translatedPlainText(model).contains(QStringLiteral("自动换行")));
        translated.save(QDir::tempPath() + QStringLiteral("/aishot-translate-layout.png"));
    }

    // ---- paragraph units, splitting and width-preserving layout -----------
    {
        auto makeLine = [](int id, const QString& text, const QRect& box, int paragraph) {
            OcrLine line;
            line.text = text;
            line.box = box;
            line.confidence = 0.95;
            line.lineId = id;
            line.blockId = 0;
            line.paragraphId = paragraph;
            return line;
        };
        QVector<OcrLine> wrapped;
        wrapped << makeLine(0, QStringLiteral("截图完成之后程序会自动识别画面里的文字，"), QRect(48, 36, 520, 34), 0)
                << makeLine(1, QStringLiteral("然后把它们连成完整的句子交给本地模型翻译，"), QRect(48, 76, 520, 34), 0)
                << makeLine(2, QStringLiteral("最后把译文按原来的行宽覆盖回原位。"), QRect(48, 116, 420, 34), 0);
        const QVector<TranslateItem> grouped = planTranslation(wrapped, Direction::ZhEn);
        log.check(QStringLiteral("paragraph: wrapped lines become one translation unit"),
                  grouped.size() == 1 && grouped[0].translate && grouped[0].lineIds.size() == 3 &&
                    grouped[0].source == QStringLiteral("截图完成之后程序会自动识别画面里的文字，然后把它们连成完整的句子交给本地模型翻译，最后把译文按原来的行宽覆盖回原位。"),
                  grouped.isEmpty() ? QString() : grouped[0].source);

        QVector<OcrLine> separate;
        separate << makeLine(0, QStringLiteral("保存"), QRect(40, 40, 56, 34), 0)
                 << makeLine(1, QStringLiteral("取消"), QRect(40, 160, 56, 34), 1)
                 << makeLine(2, QStringLiteral("设置"), QRect(200, 40, 56, 34), 0);
        const QVector<TranslateItem> splitPlan = planTranslation(separate, Direction::ZhEn);
        log.check(QStringLiteral("paragraph: separate labels stay separate units"),
                  splitPlan.size() == 3 && splitPlan[0].translate && splitPlan[1].translate &&
                    splitPlan[2].translate && splitPlan[0].lineIds.size() == 1 &&
                    splitPlan[1].lineIds.size() == 1 && splitPlan[2].lineIds.size() == 1,
                  QStringLiteral("%1 units").arg(splitPlan.size()));

        // Two menu rows on the same column: OCR puts them in one coarse
        // paragraph, but they are independent controls and must not be joined
        // into one sentence ("Open Settings Save as...").
        QVector<OcrLine> menuRows;
        menuRows << makeLine(0, QStringLiteral("Open Settings"), QRect(45, 47, 216, 48), 0)
                 << makeLine(1, QStringLiteral("Save as."), QRect(43, 128, 140, 43), 0);
        const QVector<TranslateItem> menuPlan = planTranslation(menuRows, Direction::EnZh);
        log.check(QStringLiteral("paragraph: separate menu rows with a normal gap stay separate units"),
                  menuPlan.size() == 2 && menuPlan[0].translate && menuPlan[1].translate &&
                    menuPlan[0].lineIds.size() == 1 && menuPlan[1].lineIds.size() == 1,
                  QStringLiteral("%1 units: %2")
                    .arg(menuPlan.size())
                    .arg(menuPlan.size() > 0 ? menuPlan[0].source : QString()));

        // With the real ink boxes the same decision holds: 32 px glyphs with a
        // 49 px gap (two controls) stay apart, 24 px glyphs with an 18 px gap
        // (wrapped paragraph) join.
        QHash<int, QRect> menuInk;
        menuInk.insert(0, QRect(51, 56, 202, 32));
        menuInk.insert(1, QRect(51, 137, 125, 24));
        const QVector<TranslateItem> menuInkPlan =
          planTranslation(menuRows, Direction::EnZh, false, menuInk);
        QHash<int, QRect> paraInk;
        paraInk.insert(0, QRect(50, 40, 464, 24));
        paraInk.insert(1, QRect(50, 82, 488, 24));
        paraInk.insert(2, QRect(50, 124, 392, 23));
        const QVector<TranslateItem> paraInkPlan =
          planTranslation(wrapped, Direction::ZhEn, false, paraInk);
        log.check(QStringLiteral("paragraph: ink-box gaps separate controls and join wrapped lines"),
                  menuInkPlan.size() == 2 && paraInkPlan.size() == 1 &&
                    paraInkPlan[0].lineIds.size() == 3,
                  QStringLiteral("controls=%1 groups, paragraph=%2 groups")
                    .arg(menuInkPlan.size())
                    .arg(paraInkPlan.size()));

        QVector<OcrLine> enLines;
        enLines << makeLine(0, QStringLiteral("This is a long sen-"), QRect(40, 40, 320, 34), 0)
                << makeLine(1, QStringLiteral("tence that wraps nicely"), QRect(40, 78, 320, 34), 0);
        const QVector<TranslateItem> enPlan = planTranslation(enLines, Direction::EnZh);
        log.check(QStringLiteral("paragraph: English lines join with spaces and re-join hyphenated words"),
                  enPlan.size() == 1 &&
                    enPlan[0].source == QStringLiteral("This is a long sentence that wraps nicely"),
                  enPlan.isEmpty() ? QString() : enPlan[0].source);

        // Splitting a paragraph translation back across lines of different widths.
        QVector<RenderLine> refs(3);
        refs[0].lineId = 0;
        refs[0].ink = QRect(48, 36, 520, 34);
        refs[0].box = refs[0].ink;
        refs[0].patch = refs[0].ink.adjusted(-2, -2, 2, 2);
        refs[0].fontSizePx = 32;
        refs[1] = refs[0];
        refs[1].lineId = 1;
        refs[1].ink = QRect(48, 76, 460, 34);
        refs[1].box = refs[1].ink;
        refs[1].patch = refs[1].ink.adjusted(-2, -2, 2, 2);
        refs[2] = refs[0];
        refs[2].lineId = 2;
        refs[2].ink = QRect(48, 116, 220, 34);
        refs[2].box = refs[2].ink;
        refs[2].patch = refs[2].ink.adjusted(-2, -2, 2, 2);

        const QString sentence = QStringLiteral("After the screenshot is finished the program recognises the text in the picture, then joins the pieces into complete sentences for the local model, and finally draws the translation back over the original line widths.");
        const QStringList pieces = splitTranslationAcrossLines(sentence, refs, Language::English);
        const QString joinedPieces = normalize(pieces.join(QStringLiteral(" ")));
        log.check(QStringLiteral("split: every line gets a piece and no word is lost"),
                  pieces.size() == 3 && !pieces[0].trimmed().isEmpty() &&
                    !pieces[1].trimmed().isEmpty() && !pieces[2].trimmed().isEmpty() &&
                    joinedPieces == normalize(sentence),
                  pieces.join(QStringLiteral(" | ")));
        bool piecesFit = true;
        QString pieceDetail;
        for (int i = 0; i < 3; ++i) {
            RenderLine l = refs[i];
            l.translation = pieces[i];
            l.hasTranslation = true;
            const FittedText f = fitTranslationText(l, QRectF(l.patch), 1.0);
            piecesFit = piecesFit && f.fits && f.bounds.left() >= l.ink.left() - 1.5 &&
                        f.bounds.width() <= l.ink.width() + 1.5;
            pieceDetail += QStringLiteral("%1: %2px x%3 w%4/%5 fits=%6 sp%7 \"%8\" | ")
                             .arg(i).arg(f.pixelSize).arg(f.bounds.left(), 0, 'f', 1)
                             .arg(f.bounds.width(), 0, 'f', 1)
                             .arg(l.ink.width()).arg(int(f.fits))
                             .arg(f.letterSpacing, 0, 'f', 2).arg(l.translation.left(12));
        }
        log.check(QStringLiteral("layout: split pieces fit the original line widths"),
                  piecesFit, pieceDetail.left(260));

        const QString cjk = QStringLiteral("这是一个用来测试按行宽拆分译文的中文句子我们继续写下去直到够长");
        const QStringList cjkPieces = splitTranslationAcrossLines(cjk, refs, Language::Chinese);
        log.check(QStringLiteral("split: CJK translation splits at characters without losing any"),
                  cjkPieces.size() == 3 && normalize(cjkPieces.join(QString())) == cjk &&
                    cjkPieces[0].size() > cjkPieces[2].size(),
                  cjkPieces.join(QStringLiteral(" | ")));
        const QStringList cjkOne = splitTranslationAcrossLines(QStringLiteral("短译文"), refs, Language::Chinese);
        log.check(QStringLiteral("split: short translation leaves extra lines empty instead of duplicating"),
                  cjkOne.size() == 3 && normalize(cjkOne.join(QString())) == QStringLiteral("短译文"),
                  cjkOne.join(QStringLiteral(" | ")));

        // Group translation applied to a real render model.
        QImage page(700, 240, QImage::Format_RGB32);
        page.fill(Qt::white);
        {
            QPainter p(&page);
            p.setFont(uiFont(24));
            p.setPen(QColor(20, 20, 24));
            p.drawText(QPointF(50, 60), wrapped[0].text);
            p.drawText(QPointF(50, 100), wrapped[1].text);
            p.drawText(QPointF(50, 140), wrapped[2].text);
        }
        OcrResult groupOcr;
        groupOcr.ok = true;
        groupOcr.imageSize = page.size();
        groupOcr.lines = wrapped;
        RenderModel groupModel = buildRenderModel(page, groupOcr);
        QHash<int, QString> groupTr;
        groupTr.insert(0, sentence);
        applyGroupTranslations(&groupModel, grouped, groupTr, Language::English);
        bool widthOk = true;
        bool anyFilled = false;
        QString widthDetail;
        for (const RenderLine& l : groupModel.lines) {
            if (!l.hasTranslation) {
                continue;
            }
            const FittedText f = fitTranslationText(l, QRectF(l.patch), 1.0);
            widthOk = widthOk && !l.translation.trimmed().isEmpty() && f.fits &&
                      f.bounds.left() >= l.ink.left() - 1.5 &&
                      f.bounds.width() <= l.ink.width() + 1.5;
            anyFilled = anyFilled || f.bounds.width() >= l.ink.width() * 0.7;
            widthDetail += QStringLiteral("%1: %2\"->%3 w%4/%5 | ")
                             .arg(l.lineId).arg(l.translation.left(12)).arg(f.pixelSize)
                             .arg(f.bounds.width(), 0, 'f', 0).arg(l.ink.width());
        }
        log.check(QStringLiteral("layout: paragraph translation is split across lines and keeps each line's width"),
                  groupModel.translated == 3 && widthOk && anyFilled, widthDetail.left(280));
        composeTranslated(groupModel, true).save(QDir::tempPath() + QStringLiteral("/aishot-translate-paragraph.png"));
    }

    // ---- vertical fit: glyph ink stays inside the original line box ---------
    {
        RenderModel m;
        QImage canvas(300, 120, QImage::Format_RGB32);
        canvas.fill(Qt::white);
        m.original = canvas;
        m.imageSize = canvas.size();
        RenderLine latin;
        latin.lineId = 0;
        latin.source = QStringLiteral("设置");
        latin.translation = QStringLiteral("Settings");
        latin.box = QRect(40, 40, 120, 28);
        latin.ink = QRect(40, 40, 120, 28);
        latin.patch = latin.ink.adjusted(-2, -2, 2, 2);
        latin.fontSizePx = 28.0 * 1.24; // the old fixed estimate
        latin.hasTranslation = true;
        latin.background.solid = QColor(Qt::white);
        latin.textColor = QColor(15, 15, 18);
        const QRectF inkF(latin.ink);
        const FittedText fitted = fitTranslationText(latin, QRectF(latin.patch), 1.0);
        log.check(QStringLiteral("vertical fit: descenders stay inside the line box"),
                  fitted.fits && fitted.glyphs.height() <= inkF.height() + 0.5 &&
                    fitted.glyphs.top() >= inkF.top() - 0.5 &&
                    fitted.glyphs.bottom() <= inkF.bottom() + 0.5 &&
                    fitted.baseline.y() > inkF.top() &&
                    fitted.baseline.y() < inkF.bottom(),
                  QStringLiteral("%1px glyphs y%2-%3 ink %4-%5 baseline %6")
                    .arg(fitted.pixelSize)
                    .arg(fitted.glyphs.top(), 0, 'f', 1)
                    .arg(fitted.glyphs.bottom(), 0, 'f', 1)
                    .arg(latin.ink.top())
                    .arg(latin.ink.bottom())
                    .arg(fitted.baseline.y(), 0, 'f', 1));
        m.lines.append(latin);
        m.byLineId.insert(0, 0);
        m.translated = 1;
        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        paintTranslationOverlay(&painter, m, QRectF(0, 0, canvas.width(), canvas.height()));
        painter.end();
        int darkBottomRows = 0;
        int darkBelowInk = 0;
        for (int y = latin.ink.top(); y <= latin.ink.bottom() + 4 && y < canvas.height(); ++y) {
            const QRgb* row = reinterpret_cast<const QRgb*>(canvas.constScanLine(y));
            for (int x = latin.ink.left(); x <= latin.ink.right(); ++x) {
                if (qGray(row[x]) < 140) {
                    if (y >= latin.ink.bottom() - 2 && y <= latin.ink.bottom()) {
                        ++darkBottomRows;
                    } else if (y > latin.ink.bottom()) {
                        ++darkBelowInk;
                    }
                }
            }
        }
        log.check(QStringLiteral("vertical fit: descender pixels are drawn and nothing leaks below the line"),
                  darkBottomRows > 0 && darkBelowInk == 0,
                  QStringLiteral("bottom rows %1 px, below ink %2 px").arg(darkBottomRows).arg(darkBelowInk));
        canvas.save(QDir::tempPath() + QStringLiteral("/aishot-translate-vertical.png"));
    }

    // ---- a split with no words for a line leaves the original visible ------
    {
        RenderModel m;
        m.imageSize = QSize(400, 160);
        RenderLine a;
        a.lineId = 0;
        a.source = QStringLiteral("第一行");
        a.box = a.ink = QRect(20, 20, 200, 26);
        a.patch = a.ink.adjusted(-2, -2, 2, 2);
        a.fontSizePx = 26.0;
        RenderLine b = a;
        b.lineId = 1;
        b.source = QStringLiteral("第二行");
        b.box = b.ink = QRect(20, 70, 200, 26);
        b.patch = b.ink.adjusted(-2, -2, 2, 2);
        m.lines << a << b;
        m.byLineId.insert(0, 0);
        m.byLineId.insert(1, 1);
        TranslateItem item;
        item.groupId = 0;
        item.lineIds = { 0, 1 };
        item.source = QStringLiteral("第一行第二行");
        item.language = Language::Chinese;
        item.translate = true;
        QHash<int, QString> groupTr;
        groupTr.insert(0, QStringLiteral("好")); // shorter than the two lines
        applyGroupTranslations(&m, { item }, groupTr, Language::Chinese);
        log.check(QStringLiteral("group: a line with no replacement text keeps its original"),
                  m.translated == 1 && m.lines.at(0).hasTranslation &&
                    m.lines.at(0).translation == QStringLiteral("好") &&
                    !m.lines.at(1).hasTranslation && m.lines.at(1).translation.isEmpty(),
                  QStringLiteral("translated=%1 line0=\"%2\" line1=\"%3\" has1=%4")
                    .arg(m.translated)
                    .arg(m.lines.at(0).translation)
                    .arg(m.lines.at(1).translation)
                    .arg(int(m.lines.at(1).hasTranslation)));
    }

    // ---- DeepSeek API backend ----------------------------------------------
    {
        log.check(QStringLiteral("deepseek: endpoint joins base paths"),
                  deepSeekEndpoint(QStringLiteral("https://api.deepseek.com")) ==
                      QStringLiteral("https://api.deepseek.com/chat/completions") &&
                    deepSeekEndpoint(QStringLiteral("https://api.deepseek.com/")) ==
                      QStringLiteral("https://api.deepseek.com/chat/completions") &&
                    deepSeekEndpoint(QStringLiteral("https://api.deepseek.com/v1")) ==
                      QStringLiteral("https://api.deepseek.com/v1/chat/completions") &&
                    deepSeekEndpoint(QStringLiteral("https://x.test/chat/completions")) ==
                      QStringLiteral("https://x.test/chat/completions"),
                  deepSeekEndpoint(QStringLiteral("https://api.deepseek.com/v1")));

        QHash<int, QString> parsed;
        QString parseError;
        const bool fencedOk = parseDeepSeekContent(
          QStringLiteral("```json\n{\"0\":\"Hello\",\"2\":\"Save\"}\n```"),
          { 0, 2 }, &parsed, &parseError);
        log.check(QStringLiteral("deepseek: fenced JSON content is parsed by id"),
                  fencedOk && parsed.value(0) == QStringLiteral("Hello") &&
                    parsed.value(2) == QStringLiteral("Save"),
                  parseError);
        const bool partialOk = parseDeepSeekContent(
          QStringLiteral("{\"0\":\"Only one\"}"), { 0, 1 }, &parsed, &parseError);
        log.check(QStringLiteral("deepseek: missing keys are reported as partial results"),
                  partialOk && parsed.size() == 1 &&
                    parsed.value(0) == QStringLiteral("Only one") &&
                    !parsed.contains(1),
                  parseError);
        const bool invalidOk = parseDeepSeekContent(
          QStringLiteral("sorry, I cannot translate"), { 0 }, &parsed, &parseError);
        log.check(QStringLiteral("deepseek: non-JSON content is rejected with a reason"),
                  !invalidOk && !parseError.isEmpty(), parseError);

        auto httpResponse = [](int status,
                               const QByteArray& reason,
                               const QByteArray& body) {
            return QByteArrayLiteral("HTTP/1.1 ") + QByteArray::number(status) +
                   QByteArrayLiteral(" ") + reason +
                   QByteArrayLiteral("\r\nContent-Type: application/json\r\n"
                                     "Content-Length: ") +
                   QByteArray::number(body.size()) +
                   QByteArrayLiteral("\r\nConnection: close\r\n\r\n") + body;
        };
        auto startMock = [](const QByteArray& response,
                            QSharedPointer<QByteArray> captured) -> QTcpServer* {
            auto* server = new QTcpServer();
            QObject::connect(server,
                             &QTcpServer::newConnection,
                             server,
                             [server, response, captured]() {
                                 QTcpSocket* socket =
                                   server->nextPendingConnection();
                                 auto buffer = QSharedPointer<QByteArray>::create();
                                 auto responded = QSharedPointer<bool>::create(false);
                                 QObject::connect(
                                   socket,
                                   &QTcpSocket::readyRead,
                                   socket,
                                   [socket, response, captured, buffer, responded]() {
                                       buffer->append(socket->readAll());
                                       if (*responded) {
                                           return;
                                       }
                                       const int headerEnd =
                                         buffer->indexOf("\r\n\r\n");
                                       if (headerEnd < 0) {
                                           return;
                                       }
                                       int contentLength = 0;
                                       const QList<QByteArray> lines =
                                         buffer->left(headerEnd).split('\n');
                                       for (const QByteArray& line : lines) {
                                           const QByteArray trimmed = line.trimmed();
                                           if (trimmed.toLower().startsWith(
                                                 "content-length:")) {
                                               contentLength =
                                                 trimmed.mid(15).trimmed().toInt();
                                           }
                                       }
                                       if (buffer->size() <
                                           headerEnd + 4 + contentLength) {
                                           return;
                                       }
                                       *responded = true;
                                       *captured = *buffer;
                                       socket->write(response);
                                       socket->flush();
                                       socket->disconnectFromHost();
                                   });
                                 QObject::connect(socket,
                                                  &QTcpSocket::disconnected,
                                                  socket,
                                                  &QObject::deleteLater);
                             });
            server->listen(QHostAddress::LocalHost, 0);
            return server;
        };

        {
            auto captured = QSharedPointer<QByteArray>::create();
            const QByteArray apiBody =
              QByteArrayLiteral(
                "{\"choices\":[{\"message\":{\"role\":\"assistant\","
                "\"content\":\"{\\\"0\\\":\\\"Hello world\\\",\\\"2\\\":\\\"Save\\\"}\"}}]}");
            QTcpServer* server =
              startMock(httpResponse(200, "OK", apiBody), captured);
            DeepSeekConfig config;
            config.apiKey = QStringLiteral("sk-test");
            config.baseUrl = QStringLiteral("http://127.0.0.1:%1")
                               .arg(server->serverPort());
            config.model = QStringLiteral("deepseek-chat");
            config.timeoutMs = 5000;
            QVector<QPair<int, QString>> items;
            items.append({ 0, QStringLiteral("你好，世界") });
            items.append({ 2, QStringLiteral("保存") });
            const DeepSeekResult result =
              translateWithDeepSeek(QStringLiteral("zh-en"), items, config);
            server->close();
            server->deleteLater();
            const QString req = QString::fromUtf8(*captured);
            const bool requestOk =
              req.contains(QStringLiteral("Bearer sk-test")) &&
              req.contains(QStringLiteral("\"model\":\"deepseek-chat\"")) &&
              req.contains(QStringLiteral("json_object")) &&
              req.contains(QStringLiteral("English")) &&
              req.contains(QStringLiteral("\"role\":\"system\""));
            log.check(QStringLiteral("deepseek: mock server returns parsed translations"),
                      result.ok && result.translations.value(0) ==
                                     QStringLiteral("Hello world") &&
                        result.translations.value(2) == QStringLiteral("Save"),
                      result.error);
            log.check(QStringLiteral("deepseek: request carries key, model, JSON mode and target language"),
                      requestOk, req.left(160));
        }
        {
            auto captured = QSharedPointer<QByteArray>::create();
            const QByteArray apiBody =
              QByteArrayLiteral("{\"error\":{\"message\":\"Authentication Fails\"}}");
            QTcpServer* server =
              startMock(httpResponse(401, "Unauthorized", apiBody), captured);
            DeepSeekConfig config;
            config.apiKey = QStringLiteral("sk-bad");
            config.baseUrl = QStringLiteral("http://127.0.0.1:%1")
                               .arg(server->serverPort());
            config.timeoutMs = 5000;
            const DeepSeekResult result = translateWithDeepSeek(
              QStringLiteral("en-zh"),
              { { 0, QStringLiteral("Settings") } },
              config);
            server->close();
            server->deleteLater();
            log.check(QStringLiteral("deepseek: HTTP errors surface the server message"),
                      !result.ok && result.error.contains(QStringLiteral("401")) &&
                        result.error.contains(QStringLiteral("Authentication Fails")),
                      result.error);
        }
        {
            DeepSeekConfig config;
            const DeepSeekResult result = translateWithDeepSeek(
              QStringLiteral("en-zh"),
              { { 0, QStringLiteral("Settings") } },
              config);
            log.check(QStringLiteral("deepseek: a missing API key is rejected before any request"),
                      !result.ok && result.error.contains(QStringLiteral("API Key")),
                      result.error);
        }
    }

    // ---- translation engine -------------------------------------------------
    const QString modelsRoot = testModelsRootDir();
    const bool modelsInstalled = QFileInfo::exists(
      MtEngine::modelDir(modelsRoot, QStringLiteral("zh-en")) + QStringLiteral("/model.bin"));
    if (!modelsInstalled) {
        log.note(QStringLiteral("translation models not installed at %1: engine checks skipped")
                   .arg(QDir::toNativeSeparators(modelsRoot)));
    } else {
        MtEngine engine;
        QString error;
        QElapsedTimer clock;
        clock.start();
        const bool preloaded = engine.preload(QStringLiteral("zh-en"), modelsRoot, &error);
        log.check(QStringLiteral("mt: preload zh-en"), preloaded,
                  preloaded ? QStringLiteral("%1 ms").arg(clock.elapsed()) : error);

        // Missing direction reports the directory it wanted, not a crash.
        {
            MtResult missing = engine.translate(QStringLiteral("xx-yy"), modelsRoot, { QStringLiteral("hello") });
            log.check(QStringLiteral("mt: missing model gives a clear error"),
                      !missing.ok && missing.error.contains(QStringLiteral("找不到")),
                      missing.error);
        }

        {
            const QStringList inputs{ QStringLiteral("设置"), QStringLiteral("你好，世界！"),
                                      QStringLiteral("保存"), QString() };
            clock.restart();
            const MtResult result = engine.translate(QStringLiteral("zh-en"), modelsRoot, inputs);
            const QString joined = result.translations.join(QStringLiteral(" | "));
            log.check(QStringLiteral("mt zh->en: succeeds without loading again"),
                      result.ok && result.modelWasLoaded && result.loadMs == 0,
                      result.error);
            log.check(QStringLiteral("mt zh->en: translations look English"),
                      result.ok && result.translations.size() == 4 &&
                        result.translations[0].contains(QStringLiteral("etting"), Qt::CaseInsensitive) &&
                        result.translations[1].contains(QStringLiteral("Hello"), Qt::CaseInsensitive) &&
                        !result.translations[1].contains(QStringLiteral("Hello hello")) &&
                        result.translations[3].isEmpty(),
                      QStringLiteral("%1 ms: %2").arg(result.translateMs).arg(joined));
            log.check(QStringLiteral("mt zh->en: batch stays fast"),
                      result.ok && result.translateMs < 1500,
                      QStringLiteral("%1 ms for 3 lines").arg(result.translateMs));
            log.note(QStringLiteral("zh->en: %1").arg(joined));
        }

        // Kanji-only Japanese labels under an automatically resolved ja->zh
        // direction: they are script-identical to Chinese, but in a Japanese
        // capture they are source text and must be translated too.
        {
            QVector<OcrLine> jaLines(3);
            jaLines[0].text = QStringLiteral("設定を開く");
            jaLines[0].box = QRect(40, 40, 220, 34);
            jaLines[0].lineId = 0;
            jaLines[1].text = QStringLiteral("保存");
            jaLines[1].box = QRect(40, 140, 70, 34);
            jaLines[1].lineId = 1;
            jaLines[2].text = QStringLiteral("検索");
            jaLines[2].box = QRect(220, 140, 70, 34);
            jaLines[2].lineId = 2;
            const QVector<TranslateItem> explicitPlan =
              planTranslation(jaLines, Direction::JaZh);
            const QVector<TranslateItem> autoPlan =
              planTranslation(jaLines, Direction::JaZh, true);
            log.check(QStringLiteral("ja->zh auto: kanji-only labels are translated with the Japanese lines"),
                      explicitPlan.size() == 3 && explicitPlan[0].translate &&
                        !explicitPlan[1].translate && !explicitPlan[2].translate &&
                        autoPlan.size() == 3 && autoPlan[0].translate &&
                        autoPlan[1].translate && autoPlan[2].translate &&
                        autoPlan[1].language == Language::Japanese &&
                        autoPlan[2].language == Language::Japanese &&
                        autoPlan[1].source == QStringLiteral("保存"),
                      QStringLiteral("explicit %1/%2/%3 auto %4/%5/%6")
                        .arg(int(explicitPlan.value(0).translate))
                        .arg(int(explicitPlan.value(1).translate))
                        .arg(int(explicitPlan.value(2).translate))
                        .arg(int(autoPlan.value(0).translate))
                        .arg(int(autoPlan.value(1).translate))
                        .arg(int(autoPlan.value(2).translate)));
        }

        {
            const MtResult result = engine.translate(QStringLiteral("en-zh"), modelsRoot, { QStringLiteral("Open Settings"), QStringLiteral("Save as...") });
            log.check(QStringLiteral("mt en->zh: Chinese output"),
                      result.ok && result.translations.size() == 2 &&
                        result.translations[0].contains(QStringLiteral("设置")) &&
                        result.translations[1].contains(QStringLiteral("存")) &&
                        !engine.isLoaded(QStringLiteral("zh-en")) && engine.isLoaded(QStringLiteral("en-zh")),
                      result.ok ? result.translations.join(QStringLiteral(" | ")) : result.error);
            log.note(QStringLiteral("en->zh: %1").arg(result.translations.join(QStringLiteral(" | "))));
        }
        // Single-word UI labels must not repeat and must use the right sense;
        // the model needs its ">>cmn_Hans<<" target-language token for that.
        {
            const QStringList words = { QStringLiteral("Settings"), QStringLiteral("Open"),
                                        QStringLiteral("Help"), QStringLiteral("Cancel"),
                                        QStringLiteral("Save"), QStringLiteral("Search") };
            const QStringList expected = { QStringLiteral("设置"), QStringLiteral("打开"),
                                           QStringLiteral("帮助"), QStringLiteral("取消"),
                                           QStringLiteral("保存"), QStringLiteral("搜索") };
            const MtResult single = engine.translate(QStringLiteral("en-zh"), modelsRoot, words);
            bool allRight = single.ok && single.translations == expected;
            for (const QString& t : single.translations) {
                allRight = allRight && t.size() >= 2 && t.size() <= 4 &&
                           !(t.size() >= 3 && t.at(0) == t.at(1) && t.at(1) == t.at(2));
            }
            log.check(QStringLiteral("mt en->zh: single words translate once and in the right sense"),
                      allRight,
                      single.ok ? single.translations.join(QStringLiteral(" | ")) : single.error);
            log.note(QStringLiteral("en->zh single words: %1")
                       .arg(single.translations.join(QStringLiteral(" | "))));
        }
        // The reported case: a textbook paragraph with several sentences. The
        // model used to stop after the first sentence, so the others never
        // appeared; now every sentence is translated separately and joined.
        {
            const QString paragraph = QStringLiteral(
              "Do you mind being called a bad student? I mean, you know. As long as I get somewhere.");
            const MtResult multi = engine.translate(QStringLiteral("en-zh"), modelsRoot, { paragraph });
            const QString out = multi.translations.value(0);
            log.check(QStringLiteral("mt en->zh: every sentence of a paragraph is translated"),
                      multi.ok && out.contains(QStringLiteral("坏学生")) &&
                        (out.contains(QStringLiteral("我是说")) || out.contains(QStringLiteral("你知道"))) &&
                        out.contains(QStringLiteral("地方")),
                      out);
            log.note(QStringLiteral("en->zh paragraph: %1").arg(out));
        }
        {
            const MtResult zhJa = engine.translate(QStringLiteral("zh-ja"), modelsRoot, { QStringLiteral("今天天气很好"), QStringLiteral("设置") });
            const QString joined = zhJa.translations.join(QStringLiteral(" | "));
            bool hasKana = false;
            for (QChar c : joined) {
                if (c.unicode() >= 0x3040 && c.unicode() <= 0x30FF) {
                    hasKana = true;
                }
            }
            log.check(QStringLiteral("mt zh->ja: Japanese output with kana"),
                      zhJa.ok && hasKana && zhJa.translations[0].contains(QStringLiteral("天気")),
                      zhJa.ok ? joined : zhJa.error);
            log.note(QStringLiteral("zh->ja: %1").arg(joined));
            const MtResult jaZh = engine.translate(QStringLiteral("ja-zh"), modelsRoot, { QStringLiteral("設定を開く") });
            log.check(QStringLiteral("mt ja->zh: Chinese output"),
                      jaZh.ok && jaZh.translations.size() == 1 &&
                        jaZh.translations[0].contains(QStringLiteral("设置")),
                      jaZh.ok ? jaZh.translations.join(QStringLiteral(" | ")) : jaZh.error);
            log.note(QStringLiteral("ja->zh: %1").arg(jaZh.translations.join(QStringLiteral(" | "))));
        }
        // Empty input never enters the model.
        {
            const MtResult empty = engine.translate(QStringLiteral("zh-en"), modelsRoot, {});
            log.check(QStringLiteral("mt: empty batch is a no-op"), empty.ok && empty.translations.isEmpty());
        }
    }

    *reportOut = report;
    return log.failures;
}

} // namespace translate
