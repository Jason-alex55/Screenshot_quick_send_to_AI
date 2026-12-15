// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "ocrtypes.h"
#include "textanalysis.h"
#include "translationlayout.h"

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QString>
#include <QVector>

namespace translate {

// Drives the in-place translation of one selection: OCR on a worker thread,
// paragraph planning, local translation, then the layered render model that
// the capture overlay paints directly on top of the screenshot. Nothing here
// opens a window; the widget that owns it decides where and how to paint and
// when to copy the composed picture.
class InlineTranslator : public QObject
{
    Q_OBJECT
public:
    enum class State
    {
        Idle,
        Recognizing,
        Translating,
        Done,   // finished; check hasResult() for whether anything was translated
        Failed
    };

    explicit InlineTranslator(QObject* parent = nullptr);
    ~InlineTranslator() override;

    // Starts OCR + translation for a selection image (screenshot device
    // pixels). `directionId` is "auto"/empty or zh-en, en-zh, zh-ja, ja-zh.
    void start(const QImage& image, const QString& directionId = QStringLiteral("auto"));
    // Re-runs only the translation using the cached OCR lines (direction
    // changed since the last pass).
    void retranslate(const QString& directionId);
    // Drops the current selection state and invalidates pending worker answers.
    void cancel();

    void setShowTranslation(bool show);
    bool showTranslation() const { return m_showTranslation; }
    bool hasResult() const { return m_model.isValid() && m_model.anyTranslated(); }
    bool hasOcr() const { return m_ocr.ok && !m_ocr.lines.isEmpty(); }
    bool isBusy() const
    {
        return m_state == State::Recognizing || m_state == State::Translating;
    }
    State state() const { return m_state; }
    QString status() const { return m_status; }
    QString error() const { return m_error; }
    QString requestedDirection() const { return m_requestedDirection; }
    QString directionUsed() const { return m_directionUsed; }
    qint64 ocrMs() const { return m_ocrMs; }
    qint64 translateMs() const { return m_translateMs; }
    qint64 renderMs() const { return m_renderMs; }
    qint64 clickToShowMs() const { return m_clickToShowMs; }
    int itemCount() const { return m_itemCount; } // paragraph units sent to the model
    int lineCount() const { return m_lineCount; } // lines covered by those units
    const OcrResult& ocrResult() const { return m_ocr; }
    const RenderModel& model() const { return m_model; }
    const QVector<TranslateItem>& plan() const { return m_plan; }
    const QImage& image() const { return m_image; }

    // Paints patches + vector translations when showTranslation() is on.
    // `target` is where the whole selection image maps in painter coordinates.
    void paintOverlay(QPainter* painter,
                      const QRectF& target,
                      const QRect& visibleImage = QRect()) const;
    // Native-pixel result; show == false returns the untouched original.
    QImage composite(bool show) const;
    // Translations in reading order, one per line (empty lines for cleared ones).
    QString plainText() const;

signals:
    void stateChanged();
    void statusChanged(const QString& status);
    void finished(bool ok);

private slots:
    void onOcrFinished(quint64 requestId, const translate::OcrResult& result);
    void onTranslateFinished(quint64 requestId,
                             const QString& direction,
                             const QHash<int, QString>& translations,
                             const QString& error,
                             qint64 totalMs);

private:
    void setState(State state);
    void setStatus(const QString& status);
    void failWith(const QString& status, const QString& error);
    void beginTranslation();

    State m_state{ State::Idle };
    QImage m_image;
    OcrResult m_ocr;
    RenderModel m_model;
    QVector<TranslateItem> m_plan;
    QString m_requestedDirection{ QStringLiteral("auto") };
    QString m_directionUsed;
    QString m_status;
    QString m_error;
    QString m_pendingDirectionId;
    QElapsedTimer m_clickClock;
    qint64 m_ocrMs{ -1 };
    qint64 m_translateMs{ -1 };
    qint64 m_renderMs{ 0 };
    qint64 m_clickToShowMs{ -1 };
    int m_itemCount{ 0 };
    int m_lineCount{ 0 };
    bool m_showTranslation{ false };
    quint64 m_counter{ 0 };
    quint64 m_ocrRequest{ 0 };
    quint64 m_translateRequest{ 0 };
    quint64 m_translationEpoch{ 0 };
};

} // namespace translate
