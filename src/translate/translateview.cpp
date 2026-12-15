// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "translateview.h"

#include "scroll/scrolltheme.h"

#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QTimer>
#include <QWheelEvent>

#include <cmath>

namespace {

constexpr qreal kMaximumZoom = 8.0;
constexpr qreal kZoomPerNotch = 1.20;
constexpr int kFitPadding = 8;

} // namespace

TranslateView::TranslateView(QWidget* parent)
  : QWidget(parent)
{
    setMinimumSize(240, 180);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(false);
    setAttribute(Qt::WA_OpaquePaintEvent);
    applyTheme();

    m_badge = new QLabel(this);
    m_badge->setObjectName(QStringLiteral("translateBadge"));
    m_badge->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_badge->setAlignment(Qt::AlignCenter);
    m_badge->hide();

    m_badgeTimer = new QTimer(this);
    m_badgeTimer->setSingleShot(true);
    connect(m_badgeTimer, &QTimer::timeout, m_badge, &QLabel::hide);

    updateCursor();
}

void TranslateView::applyTheme()
{
    const QColor panel = scroll::panelColor();
    const QColor accent = scroll::accentColor();
    m_background = panel.darker(118);
    if (m_badge != nullptr) {
        m_badge->setStyleSheet(
          QStringLiteral("QLabel { background: %1; color: %2; border-radius: 12px;"
                         "  padding: 6px 16px; font-size: 12px; }")
            .arg(scroll::rgba(accent, 240), scroll::foregroundFor(accent)));
    }
    update();
}

void TranslateView::setModel(const translate::RenderModel& model)
{
    const bool hadImage = !m_image.isNull();
    m_model = model;
    m_image = model.original;
    if (!hadImage || m_fitted) {
        m_offset = QPointF();
        m_fitted = true;
        m_zoom = fitZoom();
        emit zoomChanged(m_zoom, m_fitted);
    } else {
        clampOffset();
    }
    updateCursor();
    update();
}

void TranslateView::setShowTranslation(bool show)
{
    if (m_showTranslation == show) {
        return;
    }
    m_showTranslation = show;
    emit showTranslationChanged(show);
    update();
}

qreal TranslateView::fitZoom() const
{
    if (m_image.isNull() || width() <= 0 || height() <= 0) {
        return 1.0;
    }
    const qreal byWidth = qreal(width() - kFitPadding) / m_image.width();
    const qreal byHeight = qreal(height() - kFitPadding) / m_image.height();
    // Never blow a small screenshot up just because the window is large.
    return qBound<qreal>(0.0005, qMin<qreal>(1.0, qMin(byWidth, byHeight)),
                         kMaximumZoom);
}

QRectF TranslateView::targetRect() const
{
    if (m_image.isNull()) {
        return QRectF();
    }
    const QSizeF scaled(m_image.width() * m_zoom, m_image.height() * m_zoom);
    const QPointF centre(width() / 2.0, height() / 2.0);
    return QRectF(centre.x() - scaled.width() / 2.0 + m_offset.x(),
                  centre.y() - scaled.height() / 2.0 + m_offset.y(),
                  scaled.width(),
                  scaled.height());
}

void TranslateView::clampOffset()
{
    const QSizeF scaled(m_image.width() * m_zoom, m_image.height() * m_zoom);
    const qreal maxX = qMax<qreal>(0.0, (scaled.width() - width()) / 2.0);
    const qreal maxY = qMax<qreal>(0.0, (scaled.height() - height()) / 2.0);
    m_offset.setX(qBound(-maxX, m_offset.x(), maxX));
    m_offset.setY(qBound(-maxY, m_offset.y(), maxY));
}

void TranslateView::setZoomAround(qreal zoom, const QPoint& anchor)
{
    if (m_image.isNull()) {
        return;
    }
    const qreal lo = fitZoom();
    zoom = qBound(lo, zoom, kMaximumZoom);
    if (qFuzzyCompare(zoom, m_zoom) && !m_fitted) {
        return;
    }
    if (zoom <= lo + 1e-6) {
        fitToWindow();
        return;
    }
    const QRectF before = targetRect();
    const QPointF point = anchor.x() < 0
                            ? QPointF(width() / 2.0, height() / 2.0)
                            : QPointF(anchor);
    const qreal u = (point.x() - before.x()) / before.width();
    const qreal v = (point.y() - before.y()) / before.height();
    m_zoom = zoom;
    m_fitted = false;
    const QSizeF scaled(m_image.width() * m_zoom, m_image.height() * m_zoom);
    const QPointF centre(width() / 2.0, height() / 2.0);
    m_offset = QPointF(point.x() - u * scaled.width() - centre.x(),
                       point.y() - v * scaled.height() - centre.y());
    clampOffset();
    updateCursor();
    emit zoomChanged(m_zoom, m_fitted);
    update();
}

void TranslateView::fitToWindow()
{
    m_fitted = true;
    m_offset = QPointF();
    m_zoom = fitZoom();
    updateCursor();
    emit zoomChanged(m_zoom, m_fitted);
    update();
}

void TranslateView::actualSize()
{
    if (m_image.isNull()) {
        return;
    }
    if (fitZoom() >= 1.0) {
        fitToWindow();
        return;
    }
    setZoomAround(1.0, QPoint(width() / 2, height() / 2));
}

void TranslateView::zoomIn()
{
    setZoomAround(m_zoom * kZoomPerNotch, QPoint(width() / 2, height() / 2));
}

void TranslateView::zoomOut()
{
    setZoomAround(m_zoom / kZoomPerNotch, QPoint(width() / 2, height() / 2));
}

void TranslateView::zoomBy(qreal factor, const QPoint& anchor)
{
    setZoomAround(m_zoom * factor, anchor);
}

QRectF TranslateView::visibleImageRect() const
{
    if (m_image.isNull() || m_zoom <= 0) {
        return QRectF();
    }
    const QRectF target = targetRect();
    const QRectF visible = target.intersected(QRectF(rect()));
    if (visible.isEmpty()) {
        return QRectF();
    }
    return QRectF((visible.x() - target.x()) / m_zoom,
                  (visible.y() - target.y()) / m_zoom,
                  visible.width() / m_zoom,
                  visible.height() / m_zoom);
}

void TranslateView::panBy(const QPointF& delta)
{
    if (m_image.isNull() || delta.isNull()) {
        return;
    }
    m_offset += delta;
    clampOffset();
    m_fitted = false;
    update();
}

void TranslateView::showBadge(const QString& text, int milliseconds)
{
    if (m_badge == nullptr || text.isEmpty()) {
        return;
    }
    m_badge->setText(text);
    m_badge->adjustSize();
    positionBadge();
    m_badge->show();
    m_badge->raise();
    m_badgeTimer->start(qMax(400, milliseconds));
}

QString TranslateView::badgeText() const
{
    return m_badge != nullptr ? m_badge->text() : QString();
}

bool TranslateView::badgeVisible() const
{
    return m_badge != nullptr && m_badge->isVisible();
}

void TranslateView::positionBadge()
{
    if (m_badge == nullptr) {
        return;
    }
    const int x = (width() - m_badge->width()) / 2;
    const int y = height() - m_badge->height() - 18;
    m_badge->move(qMax(8, x), qMax(8, y));
}

void TranslateView::updateCursor()
{
    if (m_image.isNull()) {
        unsetCursor();
        return;
    }
    setCursor(m_dragging ? Qt::ClosedHandCursor : Qt::OpenHandCursor);
}

void TranslateView::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    painter.fillRect(rect(), m_background);
    if (m_image.isNull()) {
        painter.setPen(QColor(180, 184, 192));
        painter.drawText(rect(), Qt::AlignCenter, tr("正在识别文字…"));
        return;
    }
    const QRectF target = targetRect();
    const QRectF visible = target.intersected(QRectF(rect()));
    if (visible.isEmpty() || m_zoom <= 0) {
        return;
    }
    QRect source(int(std::floor((visible.x() - target.x()) / m_zoom)) - 1,
                 int(std::floor((visible.y() - target.y()) / m_zoom)) - 1,
                 int(std::ceil(visible.width() / m_zoom)) + 2,
                 int(std::ceil(visible.height() / m_zoom)) + 2);
    source = source.intersected(m_image.rect());
    if (source.isEmpty()) {
        return;
    }
    const QRectF destination(target.x() + source.x() * m_zoom,
                             target.y() + source.y() * m_zoom,
                             source.width() * m_zoom,
                             source.height() * m_zoom);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 1.0);
    painter.drawImage(destination, m_image, source);

    if (m_showTranslation && m_model.anyTranslated()) {
        painter.save();
        painter.setClipRect(QRectF(rect()));
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        translate::paintTranslationOverlay(
          &painter, m_model, target, source.adjusted(-1, -1, 1, 1));
        painter.restore();
    }
}

void TranslateView::wheelEvent(QWheelEvent* event)
{
    if (m_image.isNull() || event->angleDelta().y() == 0) {
        event->ignore();
        return;
    }
    const qreal notches = event->angleDelta().y() / 120.0;
    zoomBy(std::pow(kZoomPerNotch, notches), event->position().toPoint());
    event->accept();
}

void TranslateView::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || m_image.isNull()) {
        QWidget::mousePressEvent(event);
        return;
    }
    m_dragging = true;
    m_pressPos = event->pos();
    m_pressOffset = m_offset;
    updateCursor();
    event->accept();
}

void TranslateView::mouseMoveEvent(QMouseEvent* event)
{
    if (!m_dragging) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    m_offset = m_pressOffset + QPointF(event->pos() - m_pressPos);
    clampOffset();
    m_fitted = false;
    update();
    event->accept();
}

void TranslateView::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && m_dragging) {
        m_dragging = false;
        updateCursor();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void TranslateView::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && !m_image.isNull()) {
        if (m_fitted) {
            actualSize();
        } else {
            fitToWindow();
        }
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void TranslateView::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (m_fitted) {
        m_zoom = fitZoom();
        m_offset = QPointF();
        emit zoomChanged(m_zoom, m_fitted);
    } else {
        clampOffset();
    }
    positionBadge();
    update();
}
