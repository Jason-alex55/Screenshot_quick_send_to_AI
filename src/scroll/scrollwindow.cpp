// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "scrollwindow.h"

#include "ai/ailogging.h"
#include "core/flameshotdaemon.h"
#include "scrolltheme.h"
#include "scrollzoomview.h"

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
#include <QShortcut>
#include "utils/uispinbox.h"
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>

namespace scroll {

namespace {

// The preview box: the whole picture, scaled into this rectangle. Fixed size on
// purpose - the bar must not grow an inch every time the capture does, and the shape
// inside is what tells the user how long the thing is getting.
constexpr int kPreviewWidth = 240;
constexpr int kPreviewBoxHeight = 240;
constexpr int kBarWidth = 268;
constexpr int kGap = 10;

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
    m_topBand = new UiSpinBox(bar);
    m_topBand->setRange(0, 2000);
    m_topBand->setSuffix(tr(" 行"));
    m_topBand->setFixedWidth(88);
    m_topBand->setToolTip(bandHint);
    auto* bottomCaption = new QLabel(tr("底栏"), bar);
    bottomCaption->setObjectName(QStringLiteral("scrollCaption"));
    bottomCaption->setToolTip(bandHint);
    m_bottomBand = new UiSpinBox(bar);
    m_bottomBand->setRange(0, 2000);
    m_bottomBand->setSuffix(tr(" 行"));
    m_bottomBand->setFixedWidth(88);
    m_bottomBand->setToolTip(bandHint);
    bands->addWidget(topCaption);
    bands->addWidget(m_topBand);
    bands->addWidget(bottomCaption);
    bands->addWidget(m_bottomBand);
    bands->addStretch(1);
    layout->addLayout(bands);

    auto* previewFrame = new QLabel(bar);
    previewFrame->setObjectName(QStringLiteral("scrollPreviewFrame"));
    previewFrame->setFixedSize(kPreviewWidth, kPreviewBoxHeight);
    previewFrame->setAlignment(Qt::AlignCenter);
    auto* previewLayout = new QVBoxLayout(previewFrame);
    previewLayout->setContentsMargins(6, 6, 6, 6);
    m_preview = new QLabel(previewFrame);
    m_preview->setObjectName(QStringLiteral("scrollPreview"));
    m_preview->setAlignment(Qt::AlignCenter);
    // Fixed, so the pixmap inside is centred instead of dragging the bar around while
    // the picture grows.
    m_preview->setFixedSize(kPreviewWidth - 12, kPreviewBoxHeight - 12);
    previewLayout->addWidget(m_preview);
    layout->addWidget(previewFrame);

    m_previewCaption = new QLabel(tr("尚无内容"), bar);
    m_previewCaption->setObjectName(QStringLiteral("scrollCaption"));
    layout->addWidget(m_previewCaption);

    setFixedWidth(kBarWidth);
    setStyleSheet(barStylesheet());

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

void ScrollWindow::setPreview(const QImage& content,
                              int totalRows,
                              const QImage& topBar,
                              const QImage& bottomBar)
{
    if (m_preview == nullptr) {
        return;
    }
    if (content.isNull()) {
        m_preview->clear();
        m_previewCaption->setText(tr("尚无内容"));
        return;
    }
    // The *whole* picture, scaled to fit the box - not the last screenful cropped out
    // of it. The scrolling canvas stays untouched: the fixed top/bottom bars (kept
    // aside by the session from one grab) are scaled into the same tiny thumbnail at
    // their proportional heights, so the preview shows the same "window with a
    // taller middle" as the finished result without copying or cropping the canvas
    // on every refresh. Cost is one nearest-neighbour resample of the output plus
    // two tiny bar strips.
    const int topH = topBar.isNull() ? 0 : topBar.height();
    const int bottomH = bottomBar.isNull() ? 0 : bottomBar.height();
    const int contentH = content.height();
    const int fullHeight = contentH + topH + bottomH;
    const QSize box(kPreviewWidth - 12, kPreviewBoxHeight - 12);
    const QSize target = fittedSize(QSize(content.width(), qMax(1, fullHeight)), box);
    if (target.isEmpty()) {
        m_preview->clear();
        return;
    }
    const int targetW = target.width();
    const int targetH = target.height();
    auto mapY = [&](int sourceY) {
        return qBound(0, int(qint64(sourceY) * targetH / qMax(1, fullHeight)),
                      targetH);
    };
    const int topRows = mapY(topH);
    const int contentRows = mapY(topH + contentH) - topRows;
    const int bottomRows = targetH - mapY(topH + contentH);

    QImage shown(target, QImage::Format_RGB32);
    shown.fill(palette().color(QPalette::Window));
    {
        QPainter painter(&shown);
        int y = 0;
        auto blit = [&](const QImage& strip, int rows) {
            if (strip.isNull() || rows <= 0) {
                return;
            }
            const QImage scaled =
              strip.scaled(targetW, rows, Qt::IgnoreAspectRatio,
                           Qt::FastTransformation);
            if (!scaled.isNull()) {
                painter.drawImage(0, y, scaled);
                y += scaled.height();
            }
        };
        blit(topBar, topRows);
        blit(content, contentRows);
        blit(bottomBar, bottomRows);
    }
    m_preview->setPixmap(QPixmap::fromImage(shown));

    const int displayRows = fullHeight > 0 ? fullHeight : totalRows;
    const qreal width = qMax(1, content.width());
    const qreal height = qMax(1, displayRows);
    const QString shape = height >= width
                            ? tr("高:宽 1:%1").arg(height / width, 0, 'f', 1)
                            : tr("宽:高 1:%1").arg(width / height, 0, 'f', 1);
    m_previewCaption->setText(tr("已拼接 %1 行 · %2 × %3 px · %4")
                                .arg(displayRows)
                                .arg(content.width())
                                .arg(displayRows)
                                .arg(shape));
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
    // The user's accent colour, so the frame around the region matches the rest of the
    // interface instead of being a private blue.
    QColor ring = ringColor();
    ring.setAlpha(200);
    painter.fillRect(rect(), ring);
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
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (screen == nullptr) {
        screen = QGuiApplication::primaryScreen();
    }
    const QRect area =
      screen != nullptr ? screen->availableGeometry() : QRect(0, 0, 1280, 720);

    auto* window = new QWidget(nullptr,
                               Qt::Window | Qt::WindowTitleHint |
                                 Qt::WindowCloseButtonHint);
    window->setObjectName(QStringLiteral("scrollResult"));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->setWindowTitle(QObject::tr("长截图结果"));
    window->setStyleSheet(resultStylesheet());

    auto* layout = new QVBoxLayout(window);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    // The picture itself: full resolution, zoomable, draggable. A 600 x 12,000 shot
    // shown as one scaled pixmap (what this window used to do) cannot be read at all.
    auto* view = new ZoomView(window);
    view->setImage(longImage);
    layout->addWidget(view, 1);

    auto* tools = new QHBoxLayout();
    tools->setContentsMargins(0, 0, 0, 0);
    tools->setSpacing(6);
    auto* fitButton = new QPushButton(QObject::tr("适应窗口"), window);
    auto* oneButton = new QPushButton(QObject::tr("1:1"), window);
    auto* outButton = new QPushButton(QObject::tr("－"), window);
    auto* inButton = new QPushButton(QObject::tr("＋"), window);
    outButton->setFixedWidth(34);
    inButton->setFixedWidth(34);
    fitButton->setToolTip(QObject::tr("整张长图装进窗口（双击图片也行）"));
    oneButton->setToolTip(QObject::tr("按原始像素显示，按住图片拖动查看"));
    outButton->setToolTip(QObject::tr("缩小（滚轮也行）"));
    inButton->setToolTip(QObject::tr("放大（滚轮也行）"));
    auto* zoomLabel = new QLabel(window);
    zoomLabel->setObjectName(QStringLiteral("scrollCaption"));
    auto* sizeLabel =
      new QLabel(QObject::tr("长图 %1 × %2 px")
                   .arg(longImage.width())
                   .arg(longImage.height()),
                 window);
    sizeLabel->setObjectName(QStringLiteral("scrollCaption"));
    tools->addWidget(fitButton);
    tools->addWidget(oneButton);
    tools->addWidget(outButton);
    tools->addWidget(inButton);
    tools->addWidget(zoomLabel);
    tools->addStretch(1);
    tools->addWidget(sizeLabel);
    layout->addLayout(tools);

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

    const auto refreshZoom = [view, zoomLabel, fitButton]() {
        zoomLabel->setText(QObject::tr("%1%").arg(qRound(view->zoom() * 100.0)));
        fitButton->setEnabled(!view->fitted());
    };
    QObject::connect(view,
                     &ZoomView::zoomChanged,
                     window,
                     [refreshZoom](qreal, bool) { refreshZoom(); });
    QObject::connect(fitButton, &QPushButton::clicked, view, &ZoomView::fitToWindow);
    QObject::connect(oneButton, &QPushButton::clicked, view, &ZoomView::actualSize);
    QObject::connect(outButton, &QPushButton::clicked, view, &ZoomView::zoomOut);
    QObject::connect(inButton, &QPushButton::clicked, view, &ZoomView::zoomIn);

    QObject::connect(copyButton,
                     &QPushButton::clicked,
                     window,
                     [longImage, view]() {
                         FlameshotDaemon::copyToClipboard(QPixmap::fromImage(longImage));
                         AiLog::info(QStringLiteral("scroll: result copied to clipboard"));
                         // Copying is silent by nature - the clipboard has no visible
                         // effect, so without this the button looks broken.
                         view->showBadge(QObject::tr("已复制到剪贴板  %1 × %2 px")
                                           .arg(longImage.width())
                                           .arg(longImage.height()));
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
    // Escape closes the result, like every other window in the application.
    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), window);
    QObject::connect(escape, &QShortcut::activated, window, &QWidget::close);

    // Start at a size that shows a normal screenshot at 1:1 and a very long one at a
    // readable fraction; fitToWindow() (queued, after the layout has run) decides the
    // rest.
    const QSize wanted = longImage.size().scaled(
      QSize(int(area.width() * 0.70), int(area.height() * 0.66)),
      Qt::KeepAspectRatio);
    // Narrow on purpose for very tall captures: the picture is fitted, so a wide window
    // would only add empty background on both sides of a thin strip.
    window->resize(qBound(360, wanted.width() + 24, qMax(360, area.width() - 40)),
                   qBound(340, wanted.height() + 128, qMax(340, area.height() - 40)));
    window->move(area.center() - QPoint(window->width() / 2, window->height() / 2));
    window->show();
    window->raise();
    window->activateWindow();
    QTimer::singleShot(0, view, [view, refreshZoom]() {
        view->fitToWindow();
        refreshZoom();
    });
}

} // namespace scroll
