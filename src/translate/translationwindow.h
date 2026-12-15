// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "ocrtypes.h"
#include "textanalysis.h"
#include "translationlayout.h"

#include <QElapsedTimer>
#include <QImage>
#include <QRect>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class TranslateView;

// The screenshot result surface for local OCR and in-place translation.
//
// It opens as soon as a capture is handed over (toolbar button or the
// "translate right after capture" setting). OCR starts in the background by
// itself; "翻译" runs the local model, and the picture then shows the
// translation over the original glyphs. The original image is never modified:
// toggling back to it is pixel-identical.
class TranslationWindow : public QWidget
{
    Q_OBJECT
public:
    // `anchor` is the global rect of the capture selection (used to place the
    // window next to it); an empty anchor centres the window on the screen.
    TranslationWindow(const QImage& screenshot,
                      const QRect& anchor = QRect(),
                      bool autoTranslate = false,
                      QWidget* parent = nullptr);
    ~TranslationWindow() override;

    // Creates, places and shows a window; also used by the toolbar hand-over
    // and by the auto-translate-after-capture path.
    static TranslationWindow* showFor(const QImage& screenshot,
                                      const QRect& anchor = QRect(),
                                      bool autoTranslate = false);

    // Accessors used by the self tests.
    TranslateView* view() const { return m_view; }
    QPushButton* translateButton() const { return m_translateButton; }
    QPushButton* toggleButton() const { return m_toggleButton; }
    QComboBox* directionBox() const { return m_directionBox; }
    QLabel* statusLabel() const { return m_statusLabel; }
    const translate::OcrResult& ocrResult() const { return m_ocr; }
    const translate::RenderModel& renderModel() const { return m_model; }
    QString lastError() const { return m_lastError; }
    bool isBusy() const { return m_translating || m_ocrBusy; }
    // Timing of the last completed translation, measured from the click (or
    // automatic trigger) to the moment the translation was rendered.
    qint64 lastClickToShowMs() const { return m_lastClickToShowMs; }
    qint64 lastTranslateMs() const { return m_lastTranslateMs; }
    qint64 ocrMs() const { return m_ocr.ocrMs; }
    bool translatedShown() const;
    // Runs one translation now (the button's slot). Safe to call from tests.
    void startTranslate();

signals:
    void ocrCompleted(bool ok);
    void translationCompleted(bool ok);

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    enum class StatusKind
    {
        Neutral,
        Busy,
        Ok,
        Error
    };

    void startOcr();
    void setStatus(const QString& text, StatusKind kind);
    translate::Direction chosenDirection(QString* error) const;
    void updateToggleButton();
    void refreshZoomLabel();
    void copyImageToClipboard();
    void copyTextToClipboard();
    void saveImage();
    void placeWindow();

    QImage m_image;
    QRect m_anchor;
    bool m_autoTranslate{ false };
    quint64 m_ocrRequest{ 0 };
    quint64 m_translateRequest{ 0 };
    quint64 m_requestCounter{ 0 };
    bool m_ocrBusy{ false };
    bool m_translating{ false };
    translate::OcrResult m_ocr;
    translate::RenderModel m_model;
    QString m_lastDirection;
    QString m_lastError;
    qint64 m_lastTranslateMs{ 0 };
    qint64 m_lastClickToShowMs{ 0 };
    QElapsedTimer m_translateClock;

    TranslateView* m_view{ nullptr };
    QComboBox* m_directionBox{ nullptr };
    QPushButton* m_translateButton{ nullptr };
    QPushButton* m_toggleButton{ nullptr };
    QLabel* m_statusLabel{ nullptr };
    QLabel* m_zoomLabel{ nullptr };
    QPushButton* m_fitButton{ nullptr };
    QPushButton* m_actualButton{ nullptr };
    QPushButton* m_zoomOutButton{ nullptr };
    QPushButton* m_zoomInButton{ nullptr };
    QPushButton* m_copyImageButton{ nullptr };
    QPushButton* m_copyTextButton{ nullptr };
    QPushButton* m_saveButton{ nullptr };
};
