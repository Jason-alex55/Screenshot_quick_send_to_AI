// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "mtengine.h"

#include "modelruntime.h"
#include "textanalysis.h"
#include "translationpolicy.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QThread>
#include <QRegularExpression>

#include <ctranslate2/translator.h>
#include <sentencepiece_processor.h>

#include <memory>
#include <string>
#include <vector>

namespace translate {

QString MtEngine::modelDir(const QString& modelsRoot, const QString& direction)
{
    return QDir(modelsRoot).filePath(QStringLiteral("translation/") + direction);
}

namespace {

// Expand ambiguous English shorthand only in prose that is about to enter
// the local en-zh model. OCR, protected literals and API input stay intact.
QString clarifyEnglish(QString text)
{
    static const QRegularExpression decade(QStringLiteral(
      R"((?i)\b(?:of|from|in|during|since|through)\s+the\s+(?:(?:early|late|mid)[ -]+)?['‘’ʼ]\s*(?=[5-9]0s\b))"));
    static const QRegularExpression transmission(QStringLiteral(
      R"((?i)\b(automatic)\s+(cars?|trucks?|vans?|sedans?|hatchbacks?|suvs?)\b(?=$|[.,!?;:]|\s+(?:of|in|from|on|for|with|and|or|are|is|that|which)\b))"));
    // Only replace the apostrophe and any OCR space before the digits.
    const QString original = text;
    auto matches = decade.globalMatch(original);
    int offset = 0;
    while (matches.hasNext()) {
        const auto match = matches.next();
        const int end = int(match.capturedEnd());
        int start = end - 1;
        while (start > match.capturedStart() && original[start].isSpace()) --start;
        text.replace(start + offset, end - start, QStringLiteral("19"));
        offset += 2 - (end - start);
    }
    text.replace(transmission, QStringLiteral("\\1 transmission \\2"));
    return text;
}

// The files a converted model needs. `model.bin` is the CTranslate2 INT8
// weights, the two .spm files tokenise source and detokenise target.
struct ModelFiles
{
    QString dir;
    QString bin;
    QString config;
    QString sourceSpm;
    QString targetSpm;
};

ModelFiles filesFor(const QString& modelsRoot, const QString& direction)
{
    const QString dir = MtEngine::modelDir(modelsRoot, direction);
    QDir d(dir);
    return { dir,
             d.filePath(QStringLiteral("model.bin")),
             d.filePath(QStringLiteral("config.json")),
             d.filePath(QStringLiteral("source.spm")),
             d.filePath(QStringLiteral("target.spm")) };
}

} // namespace

struct MtEngine::Impl
{
    struct Model
    {
        std::unique_ptr<ctranslate2::Translator> translator;
        std::unique_ptr<sentencepiece::SentencePieceProcessor> source;
        std::unique_ptr<sentencepiece::SentencePieceProcessor> target;
        // Marian language token prepended to the source when the model needs
        // one (Helsinki opus-mt-en-zh is a multi-target model: without
        // ">>cmn_Hans<<" it repeats single words and picks the wrong word
        // sense, e.g. "Open" -> "开放" and "Settings" -> "设置设置设置").
        QString sourcePrefix;
    };

    QString direction;
    QString modelsRoot;
    std::shared_ptr<Model> model; // only the current direction is kept resident

    void unload()
    {
        model.reset();
        direction.clear();
    }

    bool load(const QString& wantedDirection,
              const QString& root,
              QString* error,
              qint64* loadMs,
              bool* wasLoaded)
    {
        if (wasLoaded != nullptr) {
            *wasLoaded = false;
        }
        if (model != nullptr && direction == wantedDirection &&
            modelsRoot == root) {
            if (wasLoaded != nullptr) {
                *wasLoaded = true;
            }
            return true;
        }
        // Validate and build the new model *before* touching the resident one:
        // a failed switch (a missing direction, a broken file) must not throw
        // away the model that is already loaded and working.
        auto fail = [&](const QString& message) {
            if (error != nullptr) {
                *error = message;
            }
            return false;
        };
        if (wantedDirection.isEmpty()) {
            return fail(QStringLiteral("没有可用的翻译方向"));
        }
        // ctranslate2.dll is delay-loaded and only installed by the
        // downloadable local-translation base component. Check before any
        // CTranslate2 symbol is touched so a fresh install gets a clear
        // instruction instead of a delay-load exception.
        if (!localRuntimeInstalled(root)) {
            return fail(QStringLiteral(
              "未安装本地翻译基础组件（ctranslate2.dll、libiomp5md.dll）。"
              "请到 设置 → 翻译 → 本地翻译组件 下载后再试；也可以改用 DeepSeek API。"));
        }
        const ModelFiles files = filesFor(root, wantedDirection);
        for (const QString& path :
             { files.bin, files.config, files.sourceSpm, files.targetSpm }) {
            if (!QFileInfo::exists(path)) {
                return fail(
                  QStringLiteral("找不到 %1 翻译模型文件：%2。请把转换好的 "
                                 "CTranslate2 模型（model.bin、config.json、"
                                 "source.spm、target.spm）放到该目录，或在 设置 → "
                                 "翻译 里修改模型目录")
                    .arg(wantedDirection, QDir::toNativeSeparators(path)));
            }
        }
        QElapsedTimer clock;
        clock.start();
        try {
            auto loaded = std::make_shared<Model>();
            // One worker per physical core (SMT siblings add little for these
            // small batches and make the latency jump around when the UI is
            // painting at the same time). idealThreadCount reports logical
            // CPUs, hence the halving.
            const int workerThreads = qBound(1, QThread::idealThreadCount() / 2, 16);
            ctranslate2::ReplicaPoolConfig poolConfig;
            poolConfig.num_threads_per_replica = size_t(workerThreads);
            loaded->translator = std::make_unique<ctranslate2::Translator>(
              files.dir.toStdString(),
              ctranslate2::Device::CPU,
              ctranslate2::ComputeType::DEFAULT,
              std::vector<int>{ 0 },
              /*tensor_parallel=*/false,
              poolConfig);
            loaded->source =
              std::make_unique<sentencepiece::SentencePieceProcessor>();
            if (!loaded->source->Load(files.sourceSpm.toStdString()).ok()) {
                return fail(QStringLiteral("无法加载源语言分词模型：%1")
                              .arg(QDir::toNativeSeparators(files.sourceSpm)));
            }
            loaded->target =
              std::make_unique<sentencepiece::SentencePieceProcessor>();
            if (!loaded->target->Load(files.targetSpm.toStdString()).ok()) {
                return fail(QStringLiteral("无法加载目标语言分词模型：%1")
                              .arg(QDir::toNativeSeparators(files.targetSpm)));
            }
            // Check the vocabulary instead of hard-coding by direction name so
            // that a swapped or replaced model without the language token still
            // loads and translates (just without the prefix).
            QFile vocabulary(QDir(files.dir).filePath(
              QStringLiteral("shared_vocabulary.json")));
            if (vocabulary.open(QIODevice::ReadOnly) &&
                vocabulary.readAll().contains("\">>cmn_Hans<<\"")) {
                loaded->sourcePrefix = QStringLiteral(">>cmn_Hans<<");
            }
            // Only now replace the resident model (the old one is released
            // when `loaded` is assigned over it).
            model = loaded;
            direction = wantedDirection;
            modelsRoot = root;
            if (loadMs != nullptr) {
                *loadMs = clock.elapsed();
            }
            return true;
        } catch (const std::exception& e) {
            return fail(QStringLiteral("加载 %1 翻译模型失败：%2")
                          .arg(wantedDirection, QString::fromUtf8(e.what())));
        }
    }

    QString detokenize(const sentencepiece::SentencePieceProcessor& sp,
                       const std::vector<std::string>& tokens) const
    {
        if (tokens.empty()) {
            return QString();
        }
        std::string text;
        if (sp.Decode(tokens, &text).ok()) {
            return QString::fromStdString(text).trimmed();
        }
        // Fallback: join the pieces, turning the sentencepiece marker into a
        // space. Rarely needed; Decode handles CJK spacing better.
        std::string manual;
        for (const std::string& token : tokens) {
            for (size_t i = 0; i < token.size(); ++i) {
                if (i + 2 < token.size() && token[i] == '\xE2' &&
                    token[i + 1] == '\x96' && token[i + 2] == '\x81') {
                    manual += ' ';
                    i += 2;
                } else {
                    manual += token[i];
                }
            }
        }
        return QString::fromStdString(manual).trimmed();
    }
};

MtEngine::MtEngine()
  : d(std::make_unique<Impl>())
{}

MtEngine::~MtEngine() = default;

bool MtEngine::preload(const QString& direction,
                       const QString& modelsRoot,
                       QString* error)
{
    return d->load(direction, modelsRoot, error, nullptr, nullptr);
}

bool MtEngine::isLoaded(const QString& direction) const
{
    return d->model != nullptr && d->direction == direction;
}

QString MtEngine::loadedDirection() const
{
    return d->direction;
}

MtResult MtEngine::translate(const QString& direction,
                             const QString& modelsRoot,
                             const QStringList& texts)
{
    QElapsedTimer total;
    total.start();
    MtResult result;
    if (texts.isEmpty()) {
        result.ok = true;
        return result;
    }
    bool alreadyLoaded = false;
    QString error;
    if (!d->load(direction, modelsRoot, &error, &result.loadMs, &alreadyLoaded)) {
        result.error = error;
        result.totalMs = total.elapsed();
        return result;
    }
    result.modelWasLoaded = alreadyLoaded;
    try {
        const Impl::Model& model = *d->model;
        struct Job
        {
            int textIndex;
            int sentenceIndex;
        };
        struct Pending
        {
            QStringList sentences;
            QVector<QString> translated;
            QVector<bool> literal;
        };
        QVector<Pending> pending(texts.size());
        std::vector<Job> jobs;
        std::vector<std::vector<std::string>> input;
        // Keep enough headroom for the language token, EOS and target
        // expansion. Split the source string so that fallback is lossless.
        constexpr size_t maxPieces = 180;
        for (int ti = 0; ti < texts.size(); ++ti) {
            Pending& p = pending[ti];
            const ProtectedText protectedText(texts[ti].trimmed());
            auto append = [&](const QString& source, bool literal) {
                const int index = int(p.sentences.size());
                p.sentences.append(source);
                p.translated.append(literal ? source : QString());
                p.literal.append(literal);
                return index;
            };
            auto queue = [&](auto&& self, const QString& source) -> void {
                std::vector<std::string> pieces;
                const auto status = model.source->Encode(source.toStdString(), &pieces);
                if (!status.ok() || pieces.empty()) {
                    append(source, true);
                    return;
                }
                if (pieces.size() > maxPieces && source.size() > 1) {
                    const int middle = int(source.size() / 2);
                    int cut = middle;
                    int score = int(source.size()) * 4;
                    for (int i = qMax(1, middle / 2); i <= middle + middle / 2; ++i) {
                        const QChar ch = source[i - 1];
                        const int penalty = QStringLiteral(",;:，、；：。！？").contains(ch)
                                              ? 0 : ch.isSpace() ? middle : 2 * middle;
                        if (!ch.isHighSurrogate() && penalty + qAbs(i - middle) < score) {
                            score = penalty + qAbs(i - middle);
                            cut = i;
                        }
                    }
                    if (source[cut - 1].isHighSurrogate()) {
                        append(source, true);
                        return;
                    }
                    self(self, source.left(cut).trimmed());
                    self(self, source.mid(cut).trimmed());
                    return;
                }
                if (!model.sourcePrefix.isEmpty())
                    pieces.insert(pieces.begin(), model.sourcePrefix.toStdString());
                pieces.push_back("</s>");
                jobs.push_back({ ti, append(source, false) });
                input.push_back(std::move(pieces));
            };
            for (int i = 0; i < protectedText.parts.size(); ++i) {
                const QString& part = protectedText.parts[i];
                if (part.isEmpty()) continue;
                if (i % 2 || detectLanguage(part) == Language::Unknown) {
                    append(part, true);
                    continue;
                }
                if (part.front().isSpace()) append(QStringLiteral(" "), true);
                const QString prose = direction == QStringLiteral("en-zh")
                                        ? clarifyEnglish(part.trimmed()) : part.trimmed();
                for (const auto& sentence : splitSentences(prose))
                    if (!sentence.isEmpty()) queue(queue, sentence);
                if (part.back().isSpace()) append(QStringLiteral(" "), true);
            }
        }
        result.translations = QStringList();
        result.translations.resize(texts.size());
        if (!input.empty()) {
            ctranslate2::TranslationOptions options;
            // Greedy decoding: OPUS-MT on screenshot UI lines is short and
            // highly constrained; beam 2 doubled the batch time (5 lines
            // 758 ms -> ~470 ms on the reference laptop) without a visible
            // quality difference, and the 50-500 ms budget is per click.
            options.beam_size = 1;
            options.max_decoding_length = 256;
            options.max_input_length = 256;
            // Still needed with greedy search: without it the decoder can fall
            // into a repeat loop on short UI labels.
            options.repetition_penalty = 1.05f;
            QElapsedTimer clock;
            clock.start();
            const std::vector<ctranslate2::TranslationResult> outputs =
              model.translator->translate_batch(input, options);
            result.translateMs = clock.elapsed();
            if (outputs.size() != input.size()) {
                result.error = QStringLiteral("翻译引擎返回的结果数量不对");
                result.totalMs = total.elapsed();
                return result;
            }
            for (size_t k = 0; k < outputs.size(); ++k) {
                const Job& job = jobs[k];
                // A decoder stopped at the hard cap may have dropped the
                // tail. Leave this chunk intact in that case.
                if (outputs[k].output().size() >= options.max_decoding_length) continue;
                pending[job.textIndex].translated[job.sentenceIndex] =
                  d->detokenize(*model.target, outputs[k].output());
            }
        }
        // Put the translated sentences back together in reading order. A
        // sentence that came back empty falls back to its source so no line is
        // ever silently erased.
        const Language target = targetLanguage(directionFromId(direction));
        const bool targetCjk = target == Language::Chinese ||
                               target == Language::Japanese;
        auto isLatinWordChar = [](QChar c) {
            return c.unicode() < 128 && c.isLetterOrNumber();
        };
        for (int ti = 0; ti < pending.size(); ++ti) {
            const Pending& p = pending.at(ti);
            if (p.sentences.isEmpty()) {
                continue;
            }
            QString joined;
            for (int si = 0; si < p.sentences.size(); ++si) {
                QString piece = p.literal[si] ? p.translated[si] : p.translated[si].trimmed();
                if (piece.isEmpty()) {
                    piece = p.sentences.at(si);
                }
                if (!joined.isEmpty() && !piece.isEmpty() &&
                    !joined.back().isSpace() && !piece.front().isSpace()) {
                    const bool adjacentWords = joined.back().isLetterOrNumber() &&
                                               piece.front().isLetterOrNumber();
                    bool space = !targetCjk && (adjacentWords ||
                        (!p.literal[si] && !p.literal[si - 1]));
                    if (targetCjk && isLatinWordChar(joined.back()) &&
                        isLatinWordChar(piece.front())) {
                        space = true;
                    }
                    if (space) {
                        joined += QLatin1Char(' ');
                    }
                }
                joined += piece;
            }
            result.translations[ti] = joined;
        }
        result.ok = true;
    } catch (const std::exception& e) {
        result.ok = false;
        result.error = QStringLiteral("翻译失败：%1").arg(QString::fromUtf8(e.what()));
    }
    result.totalMs = total.elapsed();
    return result;
}

} // namespace translate
