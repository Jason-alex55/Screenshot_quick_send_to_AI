// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

// A long picture you can actually look at.
//
// A finished capture is often 600 x 12,000 pixels. Shown as one scaled pixmap - which
// is what the result window used to do - that is a grey smear 300 px wide: not enough
// to read a line, and with no way to zoom in. So the widget keeps the full resolution
// image and paints the visible part of it, which is also why a 200 MB picture does not
// need a second copy at every zoom step: only the source rectangle under the viewport
// is drawn.

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QWidget>

class QLabel;
class QTimer;

namespace scroll {

class ZoomView : public QWidget
{
    Q_OBJECT
public:
    explicit ZoomView(QWidget* parent = nullptr);

    // Takes the picture as it is. Empty clears.
    void setImage(const QImage& image);
    bool hasImage() const { return !m_image.isNull(); }
    QSize imageSize() const { return m_image.size(); }

    // Whole picture visible, nothing upscaled beyond 1:1.
    void fitToWindow();
    void actualSize();
    void zoomIn();
    void zoomOut();
    // `anchor` is in widget coordinates and stays over the same pixel of the picture
    // while it zooms - which is what makes wheel zooming feel like a map and not like
    // a slider. A default anchor means the centre.
    void zoomBy(qreal factor, const QPoint& anchor = QPoint(-1, -1));
    qreal zoom() const { return m_zoom; }
    bool fitted() const { return m_fitted; }

    // The part of the picture currently on screen, in image pixels. Everything the
    // view does (zoom, pan, clamp) is expressible in this rectangle, which is also what
    // makes it testable without a mouse.
    QRectF visibleImageRect() const;
    // Moves the picture by `delta` widget pixels, clamped so it cannot be lost off the
    // edge. What dragging calls.
    void panBy(const QPointF& delta);

    // Short message over the picture ("已复制到剪贴板"). Self hiding.
    void showBadge(const QString& text, int milliseconds = 1800);

    // Colours from Settings -> 界面配色.
    void applyTheme();

signals:
    void zoomChanged(qreal zoom, bool fitted);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    qreal fitZoom() const;
    // Where the whole picture would land, in widget coordinates.
    QRectF targetRect() const;
    void setZoomAround(qreal zoom, const QPoint& anchor);
    void clampOffset();
    void positionBadge();
    void updateCursor();

    QImage m_image;
    qreal m_zoom{ 1.0 };
    bool m_fitted{ true };
    QPointF m_offset; // pan, applied on top of "centred"
    bool m_dragging{ false };
    QPoint m_pressPos;
    QPointF m_pressOffset;
    QLabel* m_badge{ nullptr };
    QTimer* m_badgeTimer{ nullptr };
    QColor m_background;
};

} // namespace scroll
