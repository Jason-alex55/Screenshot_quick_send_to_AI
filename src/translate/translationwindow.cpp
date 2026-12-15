// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "translationwindow.h"

#include "ai/ailogging.h"
#include "core/flameshotdaemon.h"
#include "scroll/scrolltheme.h"
#include "translateservice.h"
#include "translateview.h"
#include "utils/confighandler.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QCursor>
#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QShortcut>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>

using translate::Direction;
using translate::OcrResult;
using translate::TranslateService;

namespace {

QString directionLabel(Direction direction)
{
    switch (direction) {
        case Direction::ZhEn:
            return QObject::tr("中文 → 英文");
        case Direction::EnZh:
            return QObject::tr("英文 → 中文");
        case Direction::ZhJa:
            return QObject::tr("中文 → 日文");
        case Direction::JaZh:
            return QObject::tr("日文 → 中文");
        default:
            return QString();
    }
}

} // namespace

TranslationWindow::TranslationWindow(const QImage& screenshot,
                                     const QRect& anchor,
                                     bool autoTranslate,
                                     QWidget* parent)
  : QWidget(parent)
  , m_image(screenshot)
  , m_anchor(anchor)
  , m_autoTranslate(autoTranslate)
{
    setObjectName(QStringLiteral("translateWindow"));
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("翻译 · 原位译文"));
    setWindowIcon(QIcon(QStringLiteral(":/img/app/flameshot.png")));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(scroll::resultStylesheet() +
                  QStringLiteral("QWidget#translateWindow { background: %1; }")
                    .arg(scroll::panelColor().name()));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(12, 10, 12, 10);
    root->setSpacing(8);

    // ---- top row: OCR status, direction, translate, original/translation ----
    auto* top = new QHBoxLayout();
    top->setContentsMargins(0, 0, 0, 0);
    top->setSpacing(8);
    auto* title = new QLabel(tr("本地 OCR · 原位翻译"), this);
    title->setObjectName(QStringLiteral("translateTitle"));
    top->addWidget(title);
    top->addStretch(1);

    auto* directionCaption = new QLabel(tr("语言方向"), this);
    directionCaption->setObjectName(QStringLiteral("scrollCaption"));
    top->addWidget(directionCaption);
    m_directionBox = new QComboBox(this);
    m_directionBox->setObjectName(QStringLiteral("translateDirection"));
    m_directionBox->addItem(tr("自动"), QStringLiteral("auto"));
    for (Direction direction : translate::allDirections()) {
        m_directionBox->addItem(directionLabel(direction),
                                translate::directionId(direction));
    }
    m_directionBox->setMinimumWidth(132);
    top->addWidget(m_directionBox);

    m_translateButton = new QPushButton(tr("翻译"), this);
    m_translateButton->setObjectName(QStringLiteral("translateRun"));
    m_translateButton->setDefault(true);
    m_translateButton->setEnabled(false);
    m_translateButton->setToolTip(tr("在本地翻译识别到的文字，并把译文画回原文位置"));
    top->addWidget(m_translateButton);

    m_toggleButton = new QPushButton(tr("显示原图"), this);
    m_toggleButton->setObjectName(QStringLiteral("translateToggle"));
    m_toggleButton->setEnabled(false);
    m_toggleButton->setToolTip(tr("在原图与译文之间切换（原图不会被修改）"));
    top->addWidget(m_toggleButton);
    root->addLayout(top);

    // ---- the picture -------------------------------------------------------
    m_view = new TranslateView(this);
    m_view->applyTheme();
    m_view->setModel(translate::buildRenderModel(m_image, OcrResult()));
    root->addWidget(m_view, 1);

    // ---- status ------------------------------------------------------------
    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName(QStringLiteral("translateStatus"));
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(m_statusLabel);

    // ---- bottom row: zoom + actions ---------------------------------------
    auto* bottom = new QHBoxLayout();
    bottom->setContentsMargins(0, 0, 0, 0);
    bottom->setSpacing(6);
    m_fitButton = new QPushButton(tr("适应窗口"), this);
    m_actualButton = new QPushButton(QStringLiteral("1:1"), this);
    m_zoomOutButton = new QPushButton(QStringLiteral("－"), this);
    m_zoomInButton = new QPushButton(QStringLiteral("＋"), this);
    m_zoomOutButton->setFixedWidth(34);
    m_zoomInButton->setFixedWidth(34);
    m_zoomLabel = new QLabel(this);
    m_zoomLabel->setObjectName(QStringLiteral("scrollCaption"));
    m_zoomLabel->setMinimumWidth(46);
    bottom->addWidget(m_fitButton);
    bottom->addWidget(m_actualButton);
    bottom->addWidget(m_zoomOutButton);
    bottom->addWidget(m_zoomInButton);
    bottom->addWidget(m_zoomLabel);
    bottom->addStretch(1);

    m_copyImageButton = new QPushButton(tr("复制译文"), this);
    m_copyImageButton->setObjectName(QStringLiteral("translateCopyImage"));
    m_copyTextButton = new QPushButton(tr("复制文字"), this);
    m_copyTextButton->setObjectName(QStringLiteral("translateCopyText"));
    m_saveButton = new QPushButton(tr("另存为…"), this);
    m_saveButton->setObjectName(QStringLiteral("translateSave"));
    auto* closeButton = new QPushButton(tr("关闭"), this);
    m_copyImageButton->setToolTip(tr("把当前显示的画面（译文或原图）复制到剪贴板"));
    m_copyTextButton->setToolTip(tr("把译文按行复制为纯文本"));
    bottom->addWidget(m_copyImageButton);
    bottom->addWidget(m_copyTextButton);
    bottom->addWidget(m_saveButton);
    bottom->addWidget(closeButton);
    root->addLayout(bottom);

    // ---- restore the preferred direction -----------------------------------
    {
        const QString saved = ConfigHandler().translateTargetDirection();
        const int index = m_directionBox->findData(saved.isEmpty() ? QStringLiteral("auto") : saved);
        m_directionBox->setCurrentIndex(index >= 0 ? index : 0);
    }

    // ---- wiring ------------------------------------------------------------
    auto* service = TranslateService::instance();
    connect(service,
            &TranslateService::ocrFinished,
            this,
            [this](quint64 requestId, const translate::OcrResult& result) {
                if (requestId != m_ocrRequest) {
                    return; // stale answer from a window that was closed
                }
                m_ocrBusy = false;
                m_ocr = result;
                m_lastError.clear();
                if (!result.ok) {
                    m_lastError = result.error;
                    setStatus(tr("识别失败：%1（原图已保留）").arg(result.error), StatusKind::Error);
                    m_translateButton->setEnabled(false);
                    m_toggleButton->setEnabled(false);
                    emit ocrCompleted(false);
                    return;
                }
                // The picture is already on screen; rebuild the model with the
                // detected lines (patches, backgrounds, font sizes).
                m_model = translate::buildRenderModel(m_image, m_ocr);
                m_view->setModel(m_model);
                m_view->setShowTranslation(false);
                updateToggleButton();
                if (m_ocr.lines.isEmpty()) {
                    setStatus(tr("没有识别到文字（OCR %1 ms）").arg(result.ocrMs),
                              StatusKind::Neutral);
                    m_translateButton->setEnabled(false);
                    emit ocrCompleted(true);
                    return;
                }
                const int low = m_ocr.lowConfidenceCount();
                setStatus(tr("识别到 %1 行文字%2 · OCR %3 ms（预处理 %4 · 检测 %5 · 识别 %6）")
                            .arg(m_ocr.lines.size())
                            .arg(low > 0 ? tr("，其中 %1 行置信度较低").arg(low) : QString())
                            .arg(result.ocrMs)
                            .arg(result.preprocessMs)
                            .arg(result.detectMs)
                            .arg(result.recognizeMs),
                          StatusKind::Ok);
                m_translateButton->setEnabled(true);
                AiLog::info(QStringLiteral("translate-ui: ocr lines=%1 low=%2 ms=%3")
                              .arg(m_ocr.lines.size())
                              .arg(low)
                              .arg(result.ocrMs));
                emit ocrCompleted(true);
                if (m_autoTranslate) {
                    m_autoTranslate = false;
                    startTranslate();
                }
            });
    connect(service,
            &TranslateService::translateFinished,
            this,
            [this](quint64 requestId,
                   const QString& direction,
                   const QHash<int, QString>& translations,
                   const QString& error,
                   qint64 totalMs) {
                if (requestId != m_translateRequest) {
                    return;
                }
                m_translating = false;
                m_translateButton->setEnabled(m_ocr.ok && !m_ocr.lines.isEmpty());
                m_directionBox->setEnabled(true);
                if (!error.isEmpty()) {
                    m_lastError = error;
                    setStatus(tr("翻译失败：%1（原图和 OCR 结果已保留）").arg(error),
                              StatusKind::Error);
                    AiLog::warn(QStringLiteral("translate-ui: %1 translation failed: %2")
                                  .arg(direction, error));
                    emit translationCompleted(false);
                    return;
                }
                m_lastError.clear();
                m_lastDirection = direction;
                QElapsedTimer renderClock;
                renderClock.start();
                translate::applyTranslations(&m_model, translations);
                m_view->setModel(m_model);
                m_view->setShowTranslation(true);
                const qint64 renderMs = renderClock.elapsed();
                m_lastTranslateMs = totalMs;
                m_lastClickToShowMs =
                  m_translateClock.isValid() ? m_translateClock.elapsed() : totalMs;
                updateToggleButton();
                m_toggleButton->setEnabled(m_model.anyTranslated());
                const qint64 ocrMs = m_ocr.ocrMs;
                const int low = m_ocr.lowConfidenceCount();
                setStatus(tr("翻译完成：%1 行%2 · OCR %3 ms · 翻译 %4 ms · 渲染 %5 ms · 从点击起 %6 ms")
                            .arg(m_model.translated)
                            .arg(low > 0
                                   ? tr("（原文有 %1 行置信度较低，已按识别结果翻译）").arg(low)
                                   : QString())
                            .arg(ocrMs)
                            .arg(totalMs)
                            .arg(renderMs)
                            .arg(m_lastClickToShowMs),
                          StatusKind::Ok);
                AiLog::info(QStringLiteral("translate-ui: done direction=%1 lines=%2 "
                                           "ocrMs=%3 mtMs=%4 renderMs=%5 clickToShowMs=%6")
                              .arg(direction)
                              .arg(m_model.translated)
                              .arg(ocrMs)
                              .arg(totalMs)
                              .arg(renderMs)
                              .arg(m_lastClickToShowMs));
                emit translationCompleted(true);
            });
    connect(m_translateButton, &QPushButton::clicked, this, &TranslationWindow::startTranslate);
    connect(m_toggleButton, &QPushButton::clicked, this, [this]() {
        m_view->setShowTranslation(!m_view->showTranslation());
        updateToggleButton();
    });
    connect(m_directionBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this,
            [this](int) {
                ConfigHandler().setTranslateTargetDirection(
                  m_directionBox->currentData().toString());
                // Changing the direction after a result is a request to see
                // the new one; with no result yet the translate button stays
                // the only trigger.
                if (!m_ocr.ok || m_ocr.lines.isEmpty() || m_translating) {
                    return;
                }
                if (m_model.anyTranslated() || !m_lastDirection.isEmpty()) {
                    startTranslate();
                }
            });
    connect(m_view, &TranslateView::zoomChanged, this, [this](qreal, bool) {
        refreshZoomLabel();
    });
    connect(m_view, &TranslateView::showTranslationChanged, this, [this](bool) {
        updateToggleButton();
    });
    connect(m_fitButton, &QPushButton::clicked, m_view, &TranslateView::fitToWindow);
    connect(m_actualButton, &QPushButton::clicked, m_view, &TranslateView::actualSize);
    connect(m_zoomOutButton, &QPushButton::clicked, m_view, &TranslateView::zoomOut);
    connect(m_zoomInButton, &QPushButton::clicked, m_view, &TranslateView::zoomIn);
    connect(m_copyImageButton, &QPushButton::clicked, this, &TranslationWindow::copyImageToClipboard);
    connect(m_copyTextButton, &QPushButton::clicked, this, &TranslationWindow::copyTextToClipboard);
    connect(m_saveButton, &QPushButton::clicked, this, &TranslationWindow::saveImage);
    connect(closeButton, &QPushButton::clicked, this, &QWidget::close);

    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(escape, &QShortcut::activated, this, &QWidget::close);

    refreshZoomLabel();
    updateToggleButton();
    setStatus(tr("正在识别文字…（首次使用会自动加载 OCR 模型）"), StatusKind::Busy);
    m_fitButton->setToolTip(tr("整张截图装进窗口（双击图片也行）"));
    m_zoomOutButton->setToolTip(tr("缩小（滚轮也行）"));
    m_zoomInButton->setToolTip(tr("放大（滚轮也行）"));
    m_actualButton->setToolTip(tr("按原始像素显示，按住图片拖动查看"));
    m_copyImageButton->setEnabled(true);

    // OCR starts immediately; nothing about it blocks this constructor.
    QTimer::singleShot(0, this, [this]() {
        if (!m_image.isNull()) {
            startOcr();
        }
    });
}

TranslationWindow::~TranslationWindow() = default;

bool TranslationWindow::translatedShown() const
{
    return m_view != nullptr && m_view->showTranslation() && m_model.anyTranslated();
}

TranslationWindow* TranslationWindow::showFor(const QImage& screenshot,
                                              const QRect& anchor,
                                              bool autoTranslate)
{
    if (screenshot.isNull()) {
        return nullptr;
    }
    auto* window = new TranslationWindow(screenshot, anchor, autoTranslate);
    window->placeWindow();
    window->show();
    window->raise();
    window->activateWindow();
    return window;
}

void TranslationWindow::placeWindow()
{
    QScreen* screen = nullptr;
    if (!m_anchor.isEmpty()) {
        screen = QGuiApplication::screenAt(m_anchor.center());
    }
    if (screen == nullptr) {
        screen = QGuiApplication::screenAt(QCursor::pos());
    }
    if (screen == nullptr) {
        screen = QGuiApplication::primaryScreen();
    }
    const QRect area = screen != nullptr ? screen->availableGeometry()
                                         : QRect(0, 0, 1280, 800);

    // Room for the picture plus the two tool rows and the status line.
    const int chrome = 150;
    const qreal fit = qMin<qreal>(1.0, qMin(qreal(area.width() * 0.62) / qMax(1, m_image.width()),
                                            qreal(area.height() * 0.62) / qMax(1, m_image.height())));
    const int wantedW = qBound(560, int(m_image.width() * fit) + 26, qMax(560, area.width() - 40));
    const int wantedH = qBound(400, int(m_image.height() * fit) + chrome, qMax(400, area.height() - 40));
    resize(wantedW, wantedH);

    // Next to the selection when possible (right side first, then left), so
    // the window does not cover what was just captured.
    QPoint position;
    if (!m_anchor.isEmpty()) {
        const int gap = 14;
        const int rightX = m_anchor.right() + gap;
        const int leftX = m_anchor.left() - gap - width();
        if (rightX + width() <= area.right()) {
            position.setX(rightX);
        } else if (leftX >= area.left()) {
            position.setX(leftX);
        } else {
            position.setX(area.center().x() - width() / 2);
        }
        position.setY(m_anchor.top());
        position.setY(qBound(area.top() + 8, position.y(), area.bottom() - height() - 8));
        position.setX(qBound(area.left() + 8, position.x(), area.right() - width() - 8));
    } else {
        position = area.center() - QPoint(width() / 2, height() / 2);
    }
    move(position);
}

void TranslationWindow::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    QTimer::singleShot(0, this, [this]() {
        if (m_view != nullptr) {
            m_view->fitToWindow();
            refreshZoomLabel();
        }
    });
}

void TranslationWindow::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) {
        close();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void TranslationWindow::closeEvent(QCloseEvent* event)
{
    // Invalidate outstanding requests: their answers arriving after the window
    // is gone must be ignored rather than touching a half-destroyed widget.
    ++m_ocrRequest;
    ++m_translateRequest;
    QWidget::closeEvent(event);
}

void TranslationWindow::startOcr()
{
    m_ocrBusy = true;
    m_ocr = OcrResult();
    m_ocrRequest = ++m_requestCounter;
    m_translateButton->setEnabled(false);
    m_toggleButton->setEnabled(false);
    setStatus(tr("正在识别文字…（首次使用会自动加载 OCR 模型）"), StatusKind::Busy);
    AiLog::info(QStringLiteral("translate-ui: OCR requested for %1x%2 image")
                  .arg(m_image.width())
                  .arg(m_image.height()));
    TranslateService::instance()->requestOcr(m_ocrRequest, m_image);
}

void TranslationWindow::setStatus(const QString& text, StatusKind kind)
{
    if (m_statusLabel == nullptr) {
        return;
    }
    m_statusLabel->setText(text);
    m_statusLabel->setProperty("statusKind", int(kind));
    QString color = scroll::foregroundFor(scroll::panelColor());
    switch (kind) {
        case StatusKind::Ok:
            color = QStringLiteral("#8fd18f");
            break;
        case StatusKind::Error:
            color = QStringLiteral("#ff8080");
            break;
        case StatusKind::Busy:
            color = scroll::accentColor().name();
            break;
        case StatusKind::Neutral:
            break;
    }
    m_statusLabel->setStyleSheet(
      QStringLiteral("QLabel { color: %1; font-size: 12px; }").arg(color));
}

translate::Direction TranslationWindow::chosenDirection(QString* error) const
{
    const QString id = m_directionBox->currentData().toString();
    if (id != QStringLiteral("auto")) {
        return translate::directionFromId(id);
    }
    // Automatic: look at the text OCR found. A screenshot with both Chinese
    // and Japanese lines goes by the first script seen.
    QString text;
    for (const translate::OcrLine& line : m_ocr.lines) {
        text += line.text;
        text += QLatin1Char(' ');
    }
    const Direction direction = translate::autoDirection(text);
    if (direction == Direction::None && error != nullptr) {
        *error = tr("无法判断语言方向：识别到的文字里没有中文、英文或日文，请手动选择目标语言");
    }
    return direction;
}

void TranslationWindow::startTranslate()
{
    if (m_translating || m_ocrBusy) {
        return;
    }
    if (!m_ocr.ok || m_ocr.lines.isEmpty()) {
        setStatus(tr("还没有可翻译的文字：请等待 OCR 完成，或换一张带文字的截图"), StatusKind::Neutral);
        return;
    }
    QString directionError;
    const Direction direction = chosenDirection(&directionError);
    if (direction == Direction::None) {
        m_lastError = directionError;
        setStatus(directionError, StatusKind::Error);
        emit translationCompleted(false);
        return;
    }
    const QString directionId = translate::directionId(direction);
    const QVector<translate::TranslateItem> plan =
      translate::planTranslation(m_ocr.lines, direction);
    QVector<QPair<int, QString>> items;
    for (const translate::TranslateItem& item : plan) {
        if (item.translate && !item.source.trimmed().isEmpty()) {
            items.append({ item.lineId, item.source });
        }
    }
    if (items.isEmpty()) {
        setStatus(tr("没有需要翻译的文字：识别到的内容已经是目标语言，或只有数字/符号"),
                  StatusKind::Neutral);
        return;
    }

    m_translating = true;
    m_lastError.clear();
    m_translateRequest = ++m_requestCounter;
    m_translateClock.start();
    m_translateButton->setEnabled(false);
    m_directionBox->setEnabled(false);
    setStatus(tr("正在翻译 %1 行（%2）%3…")
                .arg(items.size())
                .arg(directionLabel(direction))
                .arg(TranslateService::instance()->isMtLoaded(directionId)
                       ? QString()
                       : tr("，首次使用该方向需加载本地模型")),
              StatusKind::Busy);
    AiLog::info(QStringLiteral("translate-ui: translate request direction=%1 lines=%2")
                  .arg(directionId)
                  .arg(items.size()));
    TranslateService::instance()->requestTranslate(m_translateRequest, directionId, items);
}

void TranslationWindow::updateToggleButton()
{
    if (m_toggleButton == nullptr || m_view == nullptr) {
        return;
    }
    if (!m_model.anyTranslated()) {
        m_toggleButton->setText(tr("显示原图"));
        m_toggleButton->setEnabled(false);
        return;
    }
    // The label says what clicking will show, not what is on screen.
    m_toggleButton->setText(m_view->showTranslation() ? tr("显示原图") : tr("显示译文"));
    m_toggleButton->setEnabled(true);
}

void TranslationWindow::refreshZoomLabel()
{
    if (m_zoomLabel == nullptr || m_view == nullptr) {
        return;
    }
    m_zoomLabel->setText(tr("%1%").arg(qRound(m_view->zoom() * 100.0)));
    if (m_fitButton != nullptr) {
        m_fitButton->setEnabled(!m_view->fitted());
    }
}

void TranslationWindow::copyImageToClipboard()
{
    const bool showTranslated = m_view->showTranslation() && m_model.anyTranslated();
    const QImage output = translate::composeTranslated(m_model, showTranslated);
    if (output.isNull()) {
        return;
    }
    if (FlameshotDaemon::instance() != nullptr) {
        FlameshotDaemon::copyToClipboard(QPixmap::fromImage(output));
    } else {
        // No daemon (tests, or a direct GUI launch without the tray process):
        // put the picture on the Qt clipboard directly instead of posting it to
        // a daemon that is not there.
        QApplication::clipboard()->setImage(output);
    }
    const QString message = showTranslated
                              ? tr("已复制译文到剪贴板  %1 × %2 px")
                                  .arg(output.width())
                                  .arg(output.height())
                              : tr("已复制原图到剪贴板  %1 × %2 px")
                                  .arg(output.width())
                                  .arg(output.height());
    m_view->showBadge(message);
    AiLog::info(QStringLiteral("translate-ui: copied %1x%2 image (%3)")
                  .arg(output.width())
                  .arg(output.height())
                  .arg(showTranslated ? QStringLiteral("translated")
                                      : QStringLiteral("original")));
}

void TranslationWindow::copyTextToClipboard()
{
    const QString text = translate::translatedPlainText(m_model);
    if (FlameshotDaemon::instance() != nullptr) {
        FlameshotDaemon::copyToClipboard(text);
    } else {
        QApplication::clipboard()->setText(text);
    }
    m_view->showBadge(tr("已复制译文文字（%1 行）")
                        .arg(text.count(QLatin1Char('\n')) + 1));
}

void TranslationWindow::saveImage()
{
    const QString pictures =
      QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    const QString suggested =
      pictures + QStringLiteral("/AIShot-translate-%1.png")
                   .arg(QDateTime::currentDateTime().toString(
                     QStringLiteral("yyyyMMdd-HHmmss")));
    const QString path = QFileDialog::getSaveFileName(
      this, tr("保存翻译结果"), suggested, QStringLiteral("PNG (*.png)"));
    if (path.isEmpty()) {
        return;
    }
    const bool showTranslated = m_view->showTranslation() && m_model.anyTranslated();
    const QImage output = translate::composeTranslated(m_model, showTranslated);
    if (output.save(path, "PNG")) {
        m_view->showBadge(tr("已保存到 %1").arg(QFileInfo(path).fileName()));
        AiLog::info(QStringLiteral("translate-ui: saved %1").arg(path));
    } else {
        setStatus(tr("保存失败：%1").arg(path), StatusKind::Error);
        AiLog::warn(QStringLiteral("translate-ui: could not save %1").arg(path));
    }
}
