// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "scrollzoomview.h"

#include "scrolltheme.h"

#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QTimer>
#include <QWheelEvent>

#include <cmath>

namespace scroll {

namespace {

// Zoom limits. The lower bound is the fit zoom (you cannot zoom out past "the whole
// picture is visible"), the upper bound is 8x: past that the pixels are bigger than
// any detail and the pan maths stops being interesting.
constexpr qreal kMaximumZoom = 8.0;
// Zoom per wheel notch (120 units of angle delta), so one notch is a visible but not
// disorienting step.
constexpr qreal kZoomPerNotch = 1.20;
// Space kept around a 100%-or-larger picture is zero: a panned picture should fill the
// view rather than float in it.
constexpr int kFitPadding = 8;

} // namespace

ZoomView::ZoomView(QWidget* parent)
  : QWidget(parent)
{
    setMinimumSize(200, 160);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(false);
    setAttribute(Qt::WA_OpaquePaintEvent);
    applyTheme();

    m_badge = new QLabel(this);
    m_badge->setObjectName(QStringLiteral("scrollBadge"));
    m_badge->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_badge->setAlignment(Qt::AlignCenter);
    m_badge->hide();

    m_badgeTimer = new QTimer(this);
    m_badgeTimer->setSingleShot(true);
    connect(m_badgeTimer, &QTimer::timeout, m_badge, &QLabel::hide);

    updateCursor();
}

void ZoomView::applyTheme()
{
    const QColor panel = panelColor();
    const QColor accent = accentColor();
    // The surround is the panel colour, slightly darkened so the picture has an edge
    // even when the page itself is the same colour as the panel.
    m_background = panel.darker(115);
    if (m_badge != nullptr) {
        m_badge->setStyleSheet(
          QStringLiteral("QLabel { background: %1; color: %2; border-radius: 12px;"
                         "  padding: 6px 16px; font-size: 12px; }")
            .arg(rgba(accent, 235), foregroundFor(accent)));
    }
    update();
}

void ZoomView::setImage(const QImage& image)
{
    m_image = image;
    m_offset = QPointF();
    m_fitted = true;
    m_zoom = fitZoom();
    if (m_badge != nullptr) {
        m_badge->hide();
    }
    updateCursor();
    emit zoomChanged(m_zoom, m_fitted);
    update();
}

qreal ZoomView::fitZoom() const
{
    if (m_image.isNull() || width() <= 0 || height() <= 0) {
        return 1.0;
    }
    const qreal byWidth = qreal(width() - kFitPadding) / m_image.width();
    const qreal byHeight = qreal(height() - kFitPadding) / m_image.height();
    // Never upscale just because the window is large: a 300 px wide shot shown at 100%
    // is what the user expects, not a blurry 4x version of it.
    return qBound<qreal>(0.0005, qMin(1.0, qMin(byWidth, byHeight)), kMaximumZoom);
}

QRectF ZoomView::targetRect() const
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

void ZoomView::clampOffset()
{
    const QSizeF scaled(m_image.width() * m_zoom, m_image.height() * m_zoom);
    // When the picture is larger than the view, its edges may not come inside the
    // view; when it is smaller, it stays centred.
    const qreal maxX = qMax<qreal>(0.0, (scaled.width() - width()) / 2.0);
    const qreal maxY = qMax<qreal>(0.0, (scaled.height() - height()) / 2.0);
    m_offset.setX(qBound(-maxX, m_offset.x(), maxX));
    m_offset.setY(qBound(-maxY, m_offset.y(), maxY));
}

void ZoomView::setZoomAround(qreal zoom, const QPoint& anchor)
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
    // Which fraction of the picture sits under the anchor right now; it must sit under
    // it after the zoom too.
    const QRectF before = targetRect();
    const QPointF point = anchor.x() < 0
                            ? QPointF(width() / 2.0, height() / 2.0)
                            : QPointF(anchor);
    const qreal fx = before.width() > 0
                       ? qBound<qreal>(0.0, (point.x() - before.x()) / before.width(), 1.0)
                       : 0.5;
    const qreal fy = before.height() > 0
                       ? qBound<qreal>(0.0, (point.y() - before.y()) / before.height(), 1.0)
                       : 0.5;

    m_zoom = zoom;
    m_fitted = false;
    const QSizeF scaled(m_image.width() * m_zoom, m_image.height() * m_zoom);
    m_offset = QPointF(point.x() - (width() / 2.0 - scaled.width() / 2.0) -
                         fx * scaled.width(),
                       point.y() - (height() / 2.0 - scaled.height() / 2.0) -
                         fy * scaled.height());
    clampOffset();
    updateCursor();
    emit zoomChanged(m_zoom, m_fitted);
    update();
}

void ZoomView::fitToWindow()
{
    m_fitted = true;
    m_offset = QPointF();
    m_zoom = fitZoom();
    updateCursor();
    emit zoomChanged(m_zoom, m_fitted);
    update();
}

void ZoomView::actualSize()
{
    if (m_image.isNull()) {
        return;
    }
    if (fitZoom() >= 1.0) {
        // Already at (or below) 100% and completely visible: magnifying to 1:1 would
        // only push the edges out of view, which is not what "1:1" means here.
        fitToWindow();
        return;
    }
    setZoomAround(1.0, QPoint(width() / 2, height() / 2));
}

void ZoomView::zoomIn()
{
    setZoomAround(m_zoom * kZoomPerNotch, QPoint(width() / 2, height() / 2));
}

void ZoomView::zoomOut()
{
    setZoomAround(m_zoom / kZoomPerNotch, QPoint(width() / 2, height() / 2));
}

void ZoomView::zoomBy(qreal factor, const QPoint& anchor)
{
    setZoomAround(m_zoom * factor, anchor);
}

QRectF ZoomView::visibleImageRect() const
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

void ZoomView::panBy(const QPointF& delta)
{
    if (m_image.isNull() || delta.isNull()) {
        return;
    }
    m_offset += delta;
    clampOffset();
    // Panning is a deliberate act: the view stops being "fitted" even when the picture
    // is smaller than the window and the clamp ate the movement, because the next
    // resize must not recentre it under the user's hands.
    m_fitted = false;
    update();
}

void ZoomView::showBadge(const QString& text, int milliseconds)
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

void ZoomView::positionBadge()
{
    if (m_badge == nullptr) {
        return;
    }
    // Bottom centre, inside the picture area, so it reads as "the action you just
    // took" and never covers the top rows where the interesting part usually is.
    const int x = (width() - m_badge->width()) / 2;
    const int y = height() - m_badge->height() - 18;
    m_badge->move(qMax(8, x), qMax(8, y));
}

void ZoomView::updateCursor()
{
    if (m_image.isNull()) {
        unsetCursor();
        return;
    }
    setCursor(m_dragging ? Qt::ClosedHandCursor : Qt::OpenHandCursor);
}

void ZoomView::resizeEvent(QResizeEvent* event)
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
}

void ZoomView::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    painter.fillRect(rect(), m_background);
    if (m_image.isNull()) {
        return;
    }
    const QRectF target = targetRect();
    const QRectF visible = target.intersected(QRectF(rect()));
    if (visible.isEmpty() || m_zoom <= 0) {
        return;
    }
    // Only the part of the picture under the viewport is drawn. Scaling the whole
    // 12,000 row image on every expose is what makes naive image viewers stutter when
    // you drag them.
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
    // Below 1:1 the picture is downscaled and needs smoothing; at or above it, nearest
    // neighbour keeps text crisp and is much faster.
    painter.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 1.0);
    painter.drawImage(destination, m_image, source);
}

void ZoomView::wheelEvent(QWheelEvent* event)
{
    if (m_image.isNull() || event->angleDelta().y() == 0) {
        event->ignore();
        return;
    }
    const qreal notches = event->angleDelta().y() / 120.0;
    const qreal factor = std::pow(kZoomPerNotch, notches);
    zoomBy(factor, event->position().toPoint());
    event->accept();
}

void ZoomView::mousePressEvent(QMouseEvent* event)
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

void ZoomView::mouseMoveEvent(QMouseEvent* event)
{
    if (!m_dragging) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    m_offset = m_pressOffset + QPointF(event->pos() - m_pressPos);
    clampOffset();
    update();
    event->accept();
}

void ZoomView::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && m_dragging) {
        m_dragging = false;
        updateCursor();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void ZoomView::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || m_image.isNull()) {
        QWidget::mouseDoubleClickEvent(event);
        return;
    }
    // Double click toggles between "see everything" and "read the text".
    if (m_fitted) {
        setZoomAround(1.0, event->pos());
    } else {
        fitToWindow();
    }
    event->accept();
}

} // namespace scroll
