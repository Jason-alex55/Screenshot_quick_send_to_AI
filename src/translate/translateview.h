// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

// The picture surface of the translation window: the original screenshot at
// its own resolution plus the translated overlay on top. Zoom, pan and
// "original / translation" toggling never touch the source pixels.
//
// Only the part of the picture under the viewport is drawn (same reason as the
// long-screenshot viewer): the source is the full-resolution screenshot and
// text overlays are laid out as vectors per visible line.

#include "translationlayout.h"

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QWidget>

class QLabel;
class QTimer;

class TranslateView : public QWidget
{
    Q_OBJECT
public:
    explicit TranslateView(QWidget* parent = nullptr);

    // Hands over a (possibly updated) render model. The picture keeps the
    // current zoom unless this is the first picture or the view was fitted.
    void setModel(const translate::RenderModel& model);
    const translate::RenderModel& model() const { return m_model; }
    bool hasImage() const { return !m_image.isNull(); }

    void setShowTranslation(bool show);
    bool showTranslation() const { return m_showTranslation; }

    void fitToWindow();
    void actualSize();
    void zoomIn();
    void zoomOut();
    void zoomBy(qreal factor, const QPoint& anchor = QPoint(-1, -1));
    qreal zoom() const { return m_zoom; }
    bool fitted() const { return m_fitted; }
    QRectF visibleImageRect() const;
    void panBy(const QPointF& delta);

    void showBadge(const QString& text, int milliseconds = 1800);
    QString badgeText() const;
    bool badgeVisible() const;

    void applyTheme();

signals:
    void zoomChanged(qreal zoom, bool fitted);
    void showTranslationChanged(bool show);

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
    QRectF targetRect() const;
    void setZoomAround(qreal zoom, const QPoint& anchor);
    void clampOffset();
    void positionBadge();
    void updateCursor();

    translate::RenderModel m_model;
    QImage m_image;
    bool m_showTranslation{ true };
    qreal m_zoom{ 1.0 };
    bool m_fitted{ true };
    QPointF m_offset;
    bool m_dragging{ false };
    QPoint m_pressPos;
    QPointF m_pressOffset;
    QLabel* m_badge{ nullptr };
    QTimer* m_badgeTimer{ nullptr };
    QColor m_background;
};
