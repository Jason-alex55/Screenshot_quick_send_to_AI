// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "inlinetranslator.h"

#include "ai/ailogging.h"
#include "translateservice.h"
#include "utils/confighandler.h"

#include <QCoreApplication>
#include <QElapsedTimer>

namespace translate {

namespace {

QString directionLabel(Direction direction)
{
    switch (direction) {
        case Direction::ZhEn:
            return QStringLiteral("中文 → 英文");
        case Direction::EnZh:
            return QStringLiteral("英文 → 中文");
        case Direction::ZhJa:
            return QStringLiteral("中文 → 日文");
        case Direction::JaZh:
            return QStringLiteral("日文 → 中文");
        default:
            return QString();
    }
}

QString normalizedDirection(const QString& id)
{
    if (id.isEmpty() || id == QStringLiteral("auto")) {
        return QStringLiteral("auto");
    }
    return id;
}

} // namespace

InlineTranslator::InlineTranslator(QObject* parent)
  : QObject(parent)
{
    auto* service = TranslateService::instance();
    connect(service,
            &TranslateService::ocrFinished,
            this,
            &InlineTranslator::onOcrFinished);
    connect(service,
            &TranslateService::translateFinished,
            this,
            &InlineTranslator::onTranslateFinished);
}

InlineTranslator::~InlineTranslator() = default;

void InlineTranslator::setState(State state)
{
    if (m_state == state) {
        return;
    }
    m_state = state;
    emit stateChanged();
}

void InlineTranslator::setStatus(const QString& status)
{
    m_status = status;
    emit statusChanged(m_status);
}

void InlineTranslator::failWith(const QString& status, const QString& error)
{
    m_error = error;
    setState(State::Failed);
    setStatus(status);
}

void InlineTranslator::start(const QImage& image, const QString& directionId)
{
    // New session: invalidate every answer still in flight for the old one.
    m_image = image;
    m_ocr = OcrResult();
    m_model = RenderModel();
    m_plan.clear();
    m_requestedDirection = normalizedDirection(directionId);
    m_directionUsed.clear();
    m_error.clear();
    m_ocrMs = -1;
    m_translateMs = -1;
    m_renderMs = 0;
    m_clickToShowMs = -1;
    m_itemCount = 0;
    m_lineCount = 0;
    m_showTranslation = false;
    m_translateRequest = 0;
    if (image.isNull()) {
        m_ocrRequest = 0;
        failWith(tr("没有可识别的图像"), tr("没有可识别的图像"));
        emit finished(false);
        return;
    }
    m_ocrRequest = TranslateService::nextRequestId();
    m_clickClock.start();
    m_state = State::Recognizing;
    emit stateChanged();
    setStatus(tr("正在识别文字…（首次使用会自动加载 OCR 模型）"));
    AiLog::info(QStringLiteral("translate-inline: OCR requested for %1x%2 image")
                  .arg(image.width())
                  .arg(image.height()));
    TranslateService::instance()->requestOcr(m_ocrRequest, image);
}

void InlineTranslator::retranslate(const QString& directionId)
{
    if (!hasOcr()) {
        return;
    }
    m_translateRequest = 0;
    m_ocrRequest = 0;
    m_requestedDirection = normalizedDirection(directionId);
    m_error.clear();
    m_translateMs = -1;
    m_renderMs = 0;
    m_clickToShowMs = -1;
    m_showTranslation = false;
    m_clickClock.start();
    applyTranslations(&m_model, {});
    m_plan.clear();
    beginTranslation();
}

void InlineTranslator::cancel()
{
    m_ocrRequest = 0;
    m_translateRequest = 0;
    m_image = QImage();
    m_ocr = OcrResult();
    m_model = RenderModel();
    m_plan.clear();
    m_requestedDirection = QStringLiteral("auto");
    m_directionUsed.clear();
    m_error.clear();
    m_status.clear();
    m_ocrMs = -1;
    m_translateMs = -1;
    m_renderMs = 0;
    m_clickToShowMs = -1;
    m_itemCount = 0;
    m_lineCount = 0;
    m_showTranslation = false;
    m_clickClock.invalidate();
    setState(State::Idle);
}

void InlineTranslator::setShowTranslation(bool show)
{
    if (m_showTranslation == show) {
        return;
    }
    m_showTranslation = show;
    emit stateChanged();
}

void InlineTranslator::onOcrFinished(quint64 requestId, const OcrResult& result)
{
    if (requestId == 0 || requestId != m_ocrRequest) {
        return; // stale answer from a cancelled selection
    }
    m_ocrRequest = 0;
    m_ocr = result;
    if (!result.ok) {
        failWith(tr("识别失败：%1（原图已保留）").arg(result.error), result.error);
        emit finished(false);
        return;
    }
    m_ocrMs = result.ocrMs;
    QElapsedTimer clock;
    clock.start();
    m_model = buildRenderModel(m_image, result);
    m_renderMs = clock.elapsed();
    AiLog::info(QStringLiteral("translate-inline: ocr lines=%1 low=%2 ms=%3")
                  .arg(result.lines.size())
                  .arg(result.lowConfidenceCount())
                  .arg(result.ocrMs));
    if (result.lines.isEmpty()) {
        setState(State::Done);
        setStatus(tr("没有识别到文字（OCR %1 ms）").arg(result.ocrMs));
        emit finished(false);
        return;
    }
    beginTranslation();
}

void InlineTranslator::beginTranslation()
{
    m_error.clear();
    Direction direction = Direction::None;
    if (m_requestedDirection == QStringLiteral("auto")) {
        QString text;
        for (const OcrLine& line : m_ocr.lines) {
            text += line.text;
            text += QLatin1Char('\n');
        }
        direction = autoDirection(text);
        if (direction == Direction::None) {
            // Standalone shortcuts, paths and code deliberately have no
            // source language. Leave them on the original layer.
            if (detectLanguage(text) != Language::Unknown) {
                setState(State::Done);
                setStatus(tr("没有需要翻译的文字"));
            } else {
                failWith(tr("无法判断语言方向，请手动选择目标语言"), tr("无法判断语言方向"));
            }
            emit finished(false);
            return;
        }
    } else {
        direction = directionFromId(m_requestedDirection);
        if (direction == Direction::None) {
            failWith(tr("未知的翻译方向：%1").arg(m_requestedDirection),
                     tr("未知的翻译方向：%1").arg(m_requestedDirection));
            emit finished(false);
            return;
        }
    }

    const bool autoChosen = m_requestedDirection == QStringLiteral("auto");
    const QString id = directionId(direction);
    m_directionUsed = id;
    QHash<int, QRect> inkBoxes;
    inkBoxes.reserve(m_model.lines.size());
    for (const RenderLine& line : m_model.lines) {
        inkBoxes.insert(line.lineId, line.ink);
    }
    m_plan = planTranslation(m_ocr.lines, direction,
                             autoChosen && direction == Direction::JaZh,
                             inkBoxes);
    QVector<QPair<int, QString>> items;
    m_itemCount = 0;
    m_lineCount = 0;
    for (const TranslateItem& item : m_plan) {
        if (item.translate && !item.source.trimmed().isEmpty()) {
            items.append({ item.groupId, item.source });
            ++m_itemCount;
            m_lineCount += item.lineIds.size();
        }
    }
    if (items.isEmpty()) {
        m_showTranslation = false;
        setState(State::Done);
        setStatus(tr("没有需要翻译的文字：识别到的内容已经是目标语言，或只有数字/符号"));
        emit finished(false);
        return;
    }
    m_translateMs = -1;
    m_showTranslation = false;
    m_state = State::Translating;
    emit stateChanged();
    m_translateRequest = TranslateService::nextRequestId();
    const bool remoteBackend =
      QCoreApplication::instance() != nullptr &&
      ConfigHandler().translateBackend().trimmed().toLower() ==
        QStringLiteral("deepseek");
    if (remoteBackend) {
        setStatus(tr("正在翻译 %1 段（%2 行，%3）· DeepSeek API…")
                    .arg(items.size())
                    .arg(m_lineCount)
                    .arg(directionLabel(direction)));
    } else {
        setStatus(tr("正在翻译 %1 段（%2 行，%3）%4…")
                    .arg(items.size())
                    .arg(m_lineCount)
                    .arg(directionLabel(direction))
                    .arg(TranslateService::instance()->isMtLoaded(id)
                           ? QString()
                           : tr("，首次使用该方向需加载本地模型")));
    }
    AiLog::info(QStringLiteral("translate-inline: translate request direction=%1 groups=%2 lines=%3")
                  .arg(id)
                  .arg(items.size())
                  .arg(m_lineCount));
    TranslateService::instance()->requestTranslate(m_translateRequest, id, items);
}

void InlineTranslator::onTranslateFinished(quint64 requestId,
                                           const QString& direction,
                                           const QHash<int, QString>& translations,
                                           const QString& error,
                                           qint64 totalMs)
{
    if (requestId == 0 || requestId != m_translateRequest || direction != m_directionUsed) {
        return;
    }
    m_translateRequest = 0;
    if (!error.isEmpty()) {
        failWith(tr("翻译失败：%1（原图和 OCR 结果已保留）").arg(error), error);
        AiLog::warn(QStringLiteral("translate-inline: %1 translation failed: %2")
                      .arg(direction, error));
        emit finished(false);
        return;
    }
    QElapsedTimer clock;
    clock.start();
    applyGroupTranslations(&m_model,
                           m_plan,
                           translations,
                           targetLanguage(directionFromId(m_directionUsed)));
    m_renderMs += clock.elapsed();
    m_translateMs = totalMs;
    m_clickToShowMs = m_clickClock.isValid() ? m_clickClock.elapsed() : totalMs;
    if (!m_model.anyTranslated()) {
        const auto reason = translations.isEmpty() ? tr("没有可用的译文，已保留原图")
                                                   : tr("译文放不下，已保留原图");
        failWith(reason, reason);
        emit finished(false);
        return;
    }
    m_showTranslation = true;
    m_error.clear();
    setState(State::Done);
    const int low = m_ocr.lowConfidenceCount();
    QString status =
      tr("翻译完成：%1 行（%2 段）%3 · OCR %4 ms · 翻译 %5 ms · 从点击起 %6 ms")
        .arg(m_model.translated)
        .arg(m_itemCount)
        .arg(low > 0
               ? tr("（原文有 %1 行置信度较低，已按识别结果翻译）").arg(low)
               : QString())
        .arg(m_ocrMs)
        .arg(m_translateMs)
        .arg(m_clickToShowMs);
    const QString backendInfo = TranslateService::instance()->lastBackendInfo();
    if (!backendInfo.isEmpty()) {
        status += tr(" · 引擎：%1").arg(backendInfo);
    }
    setStatus(status);
    AiLog::info(QStringLiteral("translate-inline: done direction=%1 lines=%2 groups=%3 "
                               "ocrMs=%4 mtMs=%5 renderMs=%6 clickToShowMs=%7")
                  .arg(direction)
                  .arg(m_model.translated)
                  .arg(m_itemCount)
                  .arg(m_ocrMs)
                  .arg(m_translateMs)
                  .arg(m_renderMs)
                  .arg(m_clickToShowMs));
    emit finished(true);
}

void InlineTranslator::paintOverlay(QPainter* painter,
                                    const QRectF& target,
                                    const QRect& visibleImage) const
{
    if (painter == nullptr || !m_showTranslation || !hasResult() || target.isEmpty()) {
        return;
    }
    paintTranslationOverlay(painter, m_model, target, visibleImage);
}

QImage InlineTranslator::composite(bool show) const
{
    if (!m_model.isValid()) {
        return m_image; // nothing recognised yet: the selection itself is the picture
    }
    return composeTranslated(m_model, show && hasResult());
}

QString InlineTranslator::plainText() const
{
    if (!m_model.isValid()) {
        return QString();
    }
    return translatedPlainText(m_model);
}

} // namespace translate
