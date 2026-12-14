// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "scrollwindow.h"

#include "ai/ailogging.h"
#include "core/flameshotdaemon.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDateTime>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>

namespace scroll {

namespace {

constexpr int kPreviewWidth = 240;
constexpr int kPreviewMaxHeight = 300;
constexpr int kBarWidth = 268;
constexpr int kGap = 10;

QString stylesheet()
{
    return QStringLiteral(
      "QWidget#scrollBar { background: rgba(28, 30, 34, 238); border-radius: 10px; }"
      "QLabel { color: #e8eaee; font-size: 12px; }"
      "QLabel#scrollTitle { font-weight: 600; font-size: 13px; color: #ffffff; }"
      "QLabel#scrollStatus { color: #b8bdc7; }"
      "QLabel#scrollCaption { color: #8f95a1; font-size: 11px; }"
      "QPushButton { color: #e8eaee; background: rgba(255, 255, 255, 26);"
      "  border: 1px solid rgba(255, 255, 255, 40); border-radius: 5px;"
      "  padding: 4px 10px; font-size: 12px; }"
      "QPushButton:hover { background: rgba(255, 255, 255, 48); }"
      "QPushButton:checked { background: rgba(64, 150, 255, 170);"
      "  border-color: rgba(64, 150, 255, 220); }"
      "QSpinBox { color: #e8eaee; background: rgba(0, 0, 0, 90);"
      "  border: 1px solid rgba(255, 255, 255, 40); border-radius: 4px;"
      "  padding: 1px 2px; font-size: 11px; }"
      "QLabel#scrollPreviewFrame { background: #16181c; border-radius: 6px; }");
}

} // namespace

// ---------------------------------------------------------------------------
// ScrollWindow
// ---------------------------------------------------------------------------

ScrollWindow::ScrollWindow(const CaptureRegion& region, QWidget* parent)
  : QWidget(parent)
  , m_region(region)
{
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_DeleteOnClose, false);
    setWindowTitle(tr("长截图"));
    buildUi();
    placeBesideRegion();
}

void ScrollWindow::buildUi()
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);

    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("scrollBar"));
    outer->addWidget(bar);

    auto* layout = new QVBoxLayout(bar);
    layout->setContentsMargins(12, 10, 12, 12);
    layout->setSpacing(7);

    auto* header = new QHBoxLayout();
    header->setContentsMargins(0, 0, 0, 0);
    m_title = new QLabel(tr("长截图"), bar);
    m_title->setObjectName(QStringLiteral("scrollTitle"));
    m_stateLabel = new QLabel(tr("手动"), bar);
    m_stateLabel->setObjectName(QStringLiteral("scrollCaption"));
    header->addWidget(m_title);
    header->addStretch(1);
    header->addWidget(m_stateLabel);
    layout->addLayout(header);

    m_status = new QLabel(tr("在选区里向上滚动，软件会自动拼接"), bar);
    m_status->setObjectName(QStringLiteral("scrollStatus"));
    m_status->setWordWrap(true);
    m_status->setMinimumHeight(30);
    layout->addWidget(m_status);

    auto* buttons = new QHBoxLayout();
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->setSpacing(6);
    m_manualButton = new QPushButton(tr("手动"), bar);
    m_manualButton->setCheckable(true);
    m_manualButton->setChecked(true);
    m_autoButton = new QPushButton(tr("自动"), bar);
    m_autoButton->setCheckable(true);
    m_pauseButton = new QPushButton(tr("暂停"), bar);
    m_finishButton = new QPushButton(tr("完成"), bar);
    m_cancelButton = new QPushButton(tr("取消"), bar);
    for (QPushButton* button :
         { m_manualButton, m_autoButton, m_pauseButton, m_finishButton,
           m_cancelButton }) {
        buttons->addWidget(button);
    }
    layout->addLayout(buttons);

    auto* bands = new QHBoxLayout();
    bands->setContentsMargins(0, 0, 0, 0);
    bands->setSpacing(4);
    // "Fixed bar", not "ignore": these rows are not stitched, but they are kept once
    // in the result. The name matters - the old "忽略顶" read like they were dropped.
    const QString bandHint =
      tr("不跟着滚动的那几行（工具栏 / 输入框）。拼接时不算它们，成图里保留一次。");
    auto* topCaption = new QLabel(tr("顶栏"), bar);
    topCaption->setObjectName(QStringLiteral("scrollCaption"));
    topCaption->setToolTip(bandHint);
    m_topBand = new QSpinBox(bar);
    m_topBand->setRange(0, 2000);
    m_topBand->setSuffix(tr(" 行"));
    m_topBand->setFixedWidth(76);
    m_topBand->setToolTip(bandHint);
    auto* bottomCaption = new QLabel(tr("底栏"), bar);
    bottomCaption->setObjectName(QStringLiteral("scrollCaption"));
    bottomCaption->setToolTip(bandHint);
    m_bottomBand = new QSpinBox(bar);
    m_bottomBand->setRange(0, 2000);
    m_bottomBand->setSuffix(tr(" 行"));
    m_bottomBand->setFixedWidth(76);
    m_bottomBand->setToolTip(bandHint);
    bands->addWidget(topCaption);
    bands->addWidget(m_topBand);
    bands->addWidget(bottomCaption);
    bands->addWidget(m_bottomBand);
    bands->addStretch(1);
    layout->addLayout(bands);

    auto* previewFrame = new QLabel(bar);
    previewFrame->setObjectName(QStringLiteral("scrollPreviewFrame"));
    previewFrame->setMinimumSize(kPreviewWidth, 120);
    previewFrame->setMaximumHeight(kPreviewMaxHeight);
    previewFrame->setAlignment(Qt::AlignCenter);
    auto* previewLayout = new QVBoxLayout(previewFrame);
    previewLayout->setContentsMargins(6, 6, 6, 6);
    m_preview = new QLabel(previewFrame);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setMinimumSize(1, 1);
    previewLayout->addWidget(m_preview);
    layout->addWidget(previewFrame);

    m_previewCaption = new QLabel(tr("尚无内容"), bar);
    m_previewCaption->setObjectName(QStringLiteral("scrollCaption"));
    layout->addWidget(m_previewCaption);

    setFixedWidth(kBarWidth);
    setStyleSheet(stylesheet());

    connect(m_manualButton, &QPushButton::clicked, this, [this]() {
        emit modeRequested(0);
    });
    connect(m_autoButton, &QPushButton::clicked, this, [this]() {
        emit modeRequested(1);
    });
    connect(m_pauseButton, &QPushButton::clicked, this, [this]() {
        emit pauseRequested();
    });
    connect(m_finishButton, &QPushButton::clicked, this, [this]() {
        emit finishRequested();
    });
    connect(m_cancelButton, &QPushButton::clicked, this, [this]() {
        emit cancelRequested();
    });
    connect(m_topBand,
            QOverload<int>::of(&QSpinBox::valueChanged),
            this,
            [this](int) {
                emit bandsChanged(m_topBand->value(), m_bottomBand->value());
            });
    connect(m_bottomBand,
            QOverload<int>::of(&QSpinBox::valueChanged),
            this,
            [this](int) {
                emit bandsChanged(m_topBand->value(), m_bottomBand->value());
            });
    refreshButtons();
}

void ScrollWindow::placeBesideRegion()
{
    QScreen* screen = QGuiApplication::screenAt(m_region.logical.center());
    if (screen == nullptr) {
        screen = QGuiApplication::primaryScreen();
    }
    const QRect area =
      screen != nullptr ? screen->availableGeometry() : QRect(0, 0, 1280, 720);
    const QRect region = m_region.logical;

    const QSize size = this->sizeHint().expandedTo(QSize(kBarWidth, 260));
    const int width = qMax(kBarWidth, size.width());
    const int height = qMax(260, size.height());

    // Right of the region first (the usual case: the user selected a window that
    // does not fill the screen), then left, then below, then above. Anything that
    // would cover the captured area is only used when there is no alternative -
    // and even then the window is excluded from screen grabs, so it still cannot
    // reach the stitched picture.
    const QRect right(region.right() + kGap,
                      region.top(),
                      width,
                      height);
    const QRect left(region.left() - kGap - width, region.top(), width, height);
    const QRect below(region.left(),
                      region.bottom() + kGap,
                      width,
                      height);
    const QRect above(region.left(), region.top() - kGap - height, width, height);
    QRect target = right;
    if (!area.contains(QRect(right.topLeft(), QSize(width, qMin(height, area.height()))))) {
        if (area.contains(QRect(left.topLeft(), QSize(width, qMin(height, area.height()))))) {
            target = left;
        } else if (area.contains(
                     QRect(below.topLeft(), QSize(width, qMin(height, area.height()))))) {
            target = below;
        } else if (area.contains(
                     QRect(above.topLeft(), QSize(width, qMin(height, area.height()))))) {
            target = above;
        } else {
            // No room anywhere: bottom-right corner of the screen, floating above
            // the region.
            target = QRect(area.right() - width - kGap,
                           area.bottom() - height - kGap,
                           width,
                           height);
        }
    }
    setGeometry(target.translated(0, 0).intersected(
      QRect(target.topLeft(), QSize(width, qMin(height, area.height() + kGap)))));
}

void ScrollWindow::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    applyChrome();
}

void ScrollWindow::closeEvent(QCloseEvent* event)
{
    if (!m_closingForSession) {
        emit cancelRequested();
    }
    QWidget::closeEvent(event);
}

void ScrollWindow::applyChrome()
{
#ifdef Q_OS_WIN
    const quintptr handle = static_cast<quintptr>(winId());
    setNoActivate(handle);
    excludeFromCapture(handle);
#endif
    // The affinity call has to happen once the native window exists *and* is
    // mapped; repeating it after the first frame is free and covers older builds
    // that reject it before the window is visible.
    QTimer::singleShot(60, this, [this]() {
#ifdef Q_OS_WIN
        excludeFromCapture(static_cast<quintptr>(winId()));
#endif
    });
}

void ScrollWindow::setStatus(const QString& text)
{
    if (m_status != nullptr) {
        m_status->setText(text);
    }
}

void ScrollWindow::setState(ScrollSession::State state, ScrollSession::Mode mode)
{
    m_state = state;
    m_mode = mode;
    refreshButtons();
    if (m_stateLabel != nullptr) {
        QString label = tr("手动");
        if (m_mode == ScrollSession::Mode::Auto) {
            label = tr("自动");
        }
        switch (m_state) {
            case ScrollSession::State::Running:
                label += tr(" · 采集中");
                break;
            case ScrollSession::State::Paused:
                label += tr(" · 已暂停");
                break;
            case ScrollSession::State::Finished:
                label += tr(" · 已完成");
                break;
            case ScrollSession::State::Cancelled:
                label += tr(" · 已取消");
                break;
            default:
                break;
        }
        m_stateLabel->setText(label);
    }
}

void ScrollWindow::refreshButtons()
{
    if (m_manualButton == nullptr) {
        return;
    }
    m_manualButton->setChecked(m_mode == ScrollSession::Mode::Manual);
    m_autoButton->setChecked(m_mode == ScrollSession::Mode::Auto);
    const bool paused = m_state == ScrollSession::State::Paused;
    m_pauseButton->setText(paused ? tr("继续") : tr("暂停"));
    const bool done = m_state == ScrollSession::State::Finished ||
                      m_state == ScrollSession::State::Cancelled;
    m_manualButton->setEnabled(!done);
    m_autoButton->setEnabled(!done);
    m_pauseButton->setEnabled(!done);
    m_finishButton->setEnabled(!done);
    m_cancelButton->setEnabled(!done);
}

void ScrollWindow::setPreview(const QImage& longImage, int totalRows)
{
    if (m_preview == nullptr) {
        return;
    }
    if (longImage.isNull()) {
        m_preview->clear();
        m_previewCaption->setText(tr("尚无内容"));
        return;
    }
    // The preview is a *separate downscaled copy*; the stitched image is never
    // touched by it. Fast transformation on purpose: this runs four times a
    // second on an image that can be 20,000 rows tall.
    const QImage scaled = longImage.scaledToWidth(
      kPreviewWidth - 12, Qt::FastTransformation);
    QImage shown = scaled;
    if (scaled.height() > kPreviewMaxHeight - 12) {
        // Show the most recent part: that is what the user is watching grow.
        shown = scaled.copy(0,
                            scaled.height() - (kPreviewMaxHeight - 12),
                            scaled.width(),
                            kPreviewMaxHeight - 12);
    }
    m_preview->setPixmap(QPixmap::fromImage(shown));
    m_previewCaption->setText(
      tr("已拼接 %1 行 · %2 × %3 px")
        .arg(totalRows)
        .arg(longImage.width())
        .arg(totalRows));
}

void ScrollWindow::setIgnoreBands(int top, int bottom)
{
    if (m_topBand == nullptr) {
        return;
    }
    QSignalBlocker blockTop(m_topBand);
    QSignalBlocker blockBottom(m_bottomBand);
    m_topBand->setValue(top);
    m_bottomBand->setValue(bottom);
}

// ---------------------------------------------------------------------------
// ScrollRegionRing
// ---------------------------------------------------------------------------

ScrollRegionRing::ScrollRegionRing(const QRect& logicalRegion, QWidget* parent)
  : QWidget(parent)
  , m_region(logicalRegion)
{
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                   Qt::WindowTransparentForInput);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setWindowTitle(tr("采集区"));
    constexpr int thickness = 4;
    const QRect outer = m_region.adjusted(-thickness, -thickness, thickness,
                                          thickness);
    setGeometry(outer);
    // Only the ring itself is part of the window, so the interior stays clickable
    // for the application being captured.
    const QRegion ring = QRegion(rect()) - QRegion(QRect(thickness,
                                                         thickness,
                                                        m_region.width(),
                                                        m_region.height()));
    setMask(ring);
}

void ScrollRegionRing::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
#ifdef Q_OS_WIN
    const quintptr handle = static_cast<quintptr>(winId());
    setNoActivate(handle);
    excludeFromCapture(handle);
    QTimer::singleShot(60, this, [this]() {
        excludeFromCapture(static_cast<quintptr>(winId()));
    });
#endif
}

void ScrollRegionRing::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.fillRect(rect(), QColor(64, 150, 255, 200));
    painter.end();
}

// ---------------------------------------------------------------------------
// Result window
// ---------------------------------------------------------------------------

void showScrollResult(const QImage& longImage)
{
    if (longImage.isNull()) {
        return;
    }
    auto* window = new QWidget(nullptr,
                               Qt::Window | Qt::WindowTitleHint |
                                 Qt::WindowCloseButtonHint);
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->setWindowTitle(QObject::tr("长截图结果"));
    window->setStyleSheet(QStringLiteral(
      "QWidget { background: #1c1e22; color: #e8eaee; }"
      "QPushButton { color: #e8eaee; background: rgba(255, 255, 255, 26);"
      "  border: 1px solid rgba(255, 255, 255, 40); border-radius: 5px;"
      "  padding: 5px 12px; }"
      "QPushButton:hover { background: rgba(255, 255, 255, 48); }"));

    auto* layout = new QVBoxLayout(window);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (screen == nullptr) {
        screen = QGuiApplication::primaryScreen();
    }
    const QRect area =
      screen != nullptr ? screen->availableGeometry() : QRect(0, 0, 1280, 720);

    auto* view = new QLabel(window);
    view->setAlignment(Qt::AlignCenter);
    view->setMinimumSize(320, 240);
    const QImage shown = longImage.scaled(
      QSize(int(area.width() * 0.55), int(area.height() * 0.62)),
      Qt::KeepAspectRatio,
      Qt::SmoothTransformation);
    view->setPixmap(QPixmap::fromImage(shown));
    layout->addWidget(view, 1);

    auto* caption = new QLabel(
      QObject::tr("长图 %1 × %2 px")
        .arg(longImage.width())
        .arg(longImage.height()),
      window);
    layout->addWidget(caption);

    auto* buttons = new QHBoxLayout();
    buttons->setContentsMargins(0, 0, 0, 0);
    auto* copyButton = new QPushButton(QObject::tr("复制到剪贴板"), window);
    auto* saveButton = new QPushButton(QObject::tr("另存为…"), window);
    auto* closeButton = new QPushButton(QObject::tr("关闭"), window);
    buttons->addStretch(1);
    buttons->addWidget(copyButton);
    buttons->addWidget(saveButton);
    buttons->addWidget(closeButton);
    layout->addLayout(buttons);

    QObject::connect(copyButton, &QPushButton::clicked, window, [longImage]() {
        FlameshotDaemon::copyToClipboard(QPixmap::fromImage(longImage));
        AiLog::info(QStringLiteral("scroll: result copied to clipboard"));
    });
    QObject::connect(saveButton, &QPushButton::clicked, window, [longImage, window]() {
        const QString pictures =
          QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
        const QString suggested =
          pictures + QStringLiteral("/AIShot-scroll-%1.png")
                       .arg(QDateTime::currentDateTime().toString(
                         QStringLiteral("yyyyMMdd-HHmmss")));
        const QString path = QFileDialog::getSaveFileName(
          window, QObject::tr("保存长截图"), suggested, QStringLiteral("PNG (*.png)"));
        if (path.isEmpty()) {
            return;
        }
        if (longImage.save(path, "PNG")) {
            AiLog::info(QStringLiteral("scroll: result saved to %1").arg(path));
        } else {
            AiLog::warn(QStringLiteral("scroll: could not save %1").arg(path));
        }
    });
    QObject::connect(closeButton, &QPushButton::clicked, window, &QWidget::close);

    window->resize(shown.width() + 24, shown.height() + 96);
    if (screen != nullptr) {
        window->move(area.center() - QPoint(window->width() / 2,
                                            window->height() / 2));
    }
    window->show();
    window->raise();
}

} // namespace scroll
