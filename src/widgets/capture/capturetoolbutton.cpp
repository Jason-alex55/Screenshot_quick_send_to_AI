// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "capturetoolbutton.h"
#include "utils/uitheme.h"
#include "tools/capturetool.h"
#include "tools/toolfactory.h"
#include "utils/confighandler.h"
#include "utils/globalvalues.h"

#include <QIcon>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <map>

CaptureToolButton::CaptureToolButton(const CaptureTool::Type t, QWidget* parent)
  : CaptureButton(parent)
  , m_buttonType(t)
{
    for (auto* animation : { &m_hover, &m_press, &m_reveal }) {
        connect(animation, &QVariantAnimation::valueChanged, this, [this] { update(); });
    }
    initButton();
    connect(&UiTheme::instance(), &UiTheme::changed, this, [this] { update(); });
}

CaptureToolButton::~CaptureToolButton()
{
    delete m_tool;
}

void CaptureToolButton::initButton()
{
    m_tool = ToolFactory().CreateTool(m_buttonType, this);

    const int side = GlobalValues::buttonBaseSize();
    setFixedSize(side, side);
    setMask(QRegion(rect().adjusted(-1, -1, 1, 1), QRegion::Ellipse));

    // Set a tooltip showing a shortcut in parentheses (if there is a shortcut)
    QString tooltip = m_tool->description();
    QString shortcut =
      ConfigHandler().shortcut(QVariant::fromValue(m_buttonType).toString());
    if (m_buttonType == CaptureTool::TYPE_COPY &&
        ConfigHandler().copyOnDoubleClick()) {
        tooltip += QStringLiteral(" (%1Left Double-Click)")
                     .arg(shortcut.isEmpty() ? QString() : shortcut + " or ");
    } else if (!shortcut.isEmpty()) {
        tooltip += QStringLiteral(" (%1)").arg(shortcut);
    }
    tooltip.replace("Return", "Enter");
    setToolTip(tooltip);
}

const QList<CaptureTool::Type>& CaptureToolButton::getIterableButtonTypes()
{
    return iterableButtonTypes;
}

QIcon CaptureToolButton::icon() const
{
    // Keep the packaged resource available to standalone callers without
    // rasterising a second icon for every button when a capture starts.
    return m_tool->icon(UiTheme::instance().main, true);
}

// All coordinates are in a 24-point grid. Keep strokes independent of the
// pixmap scale so fractional screen scales don't rasterise twice.
bool CaptureToolButton::drawGlyph(QPainter& p, CaptureTool::Type type)
{
    p.setPen(QPen(p.pen().color(), 2.05, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    QPainterPath path;
    switch (type) {
        case CaptureTool::TYPE_PENCIL:
            path.moveTo(3, 21);
            path.lineTo(4.3, 15.8);
            path.lineTo(16.4, 3.7);
            path.quadTo(18, 2.1, 19.6, 3.7);
            path.lineTo(20.3, 4.4);
            path.quadTo(21.9, 6, 20.3, 7.6);
            path.lineTo(8.2, 19.7);
            path.closeSubpath();
            p.drawPath(path);
            p.drawLine(14, 6, 18, 10);
            break;
        case CaptureTool::TYPE_DRAWER:
            p.drawEllipse(QPointF(5, 19), 2, 2);
            p.drawEllipse(QPointF(19, 5), 2, 2);
            p.drawLine(QPointF(6.5, 17.5), QPointF(17.5, 6.5));
            break;
        case CaptureTool::TYPE_SELECTION:
            for (int i = 0; i < 4; ++i) {
                p.drawPolyline(QPolygonF{ { 3, 7 }, { 3, 3 }, { 7, 3 } });
                p.drawLine(11, 3, 13, 3);
                p.translate(24, 0);
                p.rotate(90);
            }
            break;
        case CaptureTool::TYPE_RECTANGLE:
            p.drawRoundedRect(QRectF(3, 4, 18, 16), 2.5, 2.5);
            break;
        case CaptureTool::TYPE_CIRCLE:
            p.drawEllipse(QPointF(12, 12), 9, 9);
            break;
        case CaptureTool::TYPE_MARKER:
            p.drawPolygon(QPolygonF{ { 5, 14 }, { 16, 3 }, { 21, 8 }, { 10, 19 } });
            p.drawPolyline(QPolygonF{ { 6, 15 }, { 3, 18 }, { 6, 21 }, { 9, 18 } });
            p.drawLine(12, 21, 21, 21);
            break;
        case CaptureTool::TYPE_TEXT:
            p.drawPolyline(QPolygonF{ { 4, 8 }, { 4, 4 }, { 20, 4 }, { 20, 8 } });
            p.drawLine(12, 4, 12, 20);
            p.drawLine(8, 20, 16, 20);
            break;
        case CaptureTool::TYPE_CIRCLECOUNT:
            p.drawEllipse(QPointF(12, 12), 9.5, 9.5);
            p.drawPolyline(QPolygonF{ { 10, 10 }, { 12.5, 8 }, { 12.5, 16 } });
            break;
        case CaptureTool::TYPE_PIXELATE:
            p.setBrush(p.pen().color());
            p.setPen(Qt::NoPen);
            for (int row = 0; row < 3; ++row) {
                for (int col = 0; col < 3; ++col) {
                    const qreal r = (row + col) % 2 ? 1.65 : 2.5;
                    const QPointF c(5.5 + col * 6.5, 5.5 + row * 6.5);
                    p.drawRoundedRect(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r),
                                      .8, .8);
                }
            }
            break;
        case CaptureTool::TYPE_INVERT:
            p.drawEllipse(QPointF(12, 12), 9, 9);
            path.moveTo(12, 3);
            path.arcTo(QRectF(3, 3, 18, 18), 90, 180);
            p.fillPath(path, p.pen().color());
            break;
        case CaptureTool::TYPE_MOVESELECTION:
            for (int i = 0; i < 4; ++i) {
                p.drawLine(12, 3, 12, 12);
                p.drawPolyline(QPolygonF{ { 8.5, 6 }, { 12, 2.5 }, { 15.5, 6 } });
                p.translate(24, 0);
                p.rotate(90);
            }
            break;
        case CaptureTool::TYPE_COPY:
            p.drawRoundedRect(QRectF(8, 8, 13, 13), 2.5, 2.5);
            path.moveTo(4, 16);
            path.quadTo(3, 15.5, 3, 14);
            path.lineTo(3, 5.5);
            path.quadTo(3, 3, 5.5, 3);
            path.lineTo(14, 3);
            path.quadTo(15.5, 3, 16, 4);
            p.drawPath(path);
            break;
        case CaptureTool::TYPE_SAVE:
            p.drawLine(12, 3, 12, 15);
            p.drawPolyline(QPolygonF{ { 7, 10 }, { 12, 15 }, { 17, 10 } });
            path.moveTo(3, 15);
            path.lineTo(3, 18);
            path.quadTo(3, 21, 6, 21);
            path.lineTo(18, 21);
            path.quadTo(21, 21, 21, 18);
            path.lineTo(21, 15);
            p.drawPath(path);
            break;
        case CaptureTool::TYPE_OPEN_APP:
            p.drawLine(11, 13, 21, 3);
            p.drawPolyline(QPolygonF{ { 13, 3 }, { 21, 3 }, { 21, 11 } });
            path.moveTo(9, 5);
            path.lineTo(6, 5);
            path.quadTo(3, 5, 3, 8);
            path.lineTo(3, 18);
            path.quadTo(3, 21, 6, 21);
            path.lineTo(16, 21);
            path.quadTo(19, 21, 19, 18);
            path.lineTo(19, 15);
            p.drawPath(path);
            break;
#ifdef ENABLE_IMGUR
        case CaptureTool::TYPE_IMAGEUPLOADER:
            p.drawLine(12, 4, 12, 16);
            p.drawPolyline(QPolygonF{ { 7, 9 }, { 12, 4 }, { 17, 9 } });
            p.drawLine(4, 20, 20, 20);
            break;
#endif
        case CaptureTool::TYPE_SIZEINCREASE:
            p.drawLine(12, 4, 12, 20);
            [[fallthrough]];
        case CaptureTool::TYPE_SIZEDECREASE:
            p.drawLine(4, 12, 20, 12);
            break;
        case CaptureTool::TYPE_ARROW:
            p.drawLine(20, 4, 4, 20);
            p.drawPolyline(QPolygonF{ { 4, 8 }, { 4, 20 }, { 16, 20 } });
            break;
        case CaptureTool::TYPE_REDO:
            p.translate(24, 0);
            p.scale(-1, 1);
            [[fallthrough]];
        case CaptureTool::TYPE_UNDO:
            p.drawPolyline(QPolygonF{ { 9, 3 }, { 3, 8.5 }, { 9, 14 } });
            path.moveTo(4, 8.5);
            path.lineTo(14, 8.5);
            path.cubicTo(23, 8.5, 23, 20, 14, 20);
            path.lineTo(10, 20);
            p.drawPath(path);
            break;
        case CaptureTool::TYPE_PIN:
            p.translate(12, 12);
            p.rotate(32);
            p.drawLine(-5, -9, 5, -9);
            p.drawPolyline(QPolygonF{ { -4, -9 }, { -4, -2 }, { -7, 1 }, { -7, 2 },
                                      { 7, 2 }, { 7, 1 }, { 4, -2 }, { 4, -9 } });
            p.drawLine(0, 2, 0, 11);
            break;
        case CaptureTool::TYPE_HANGROPE:
            path.moveTo(2, 4);
            path.quadTo(12, 10, 22, 4);
            p.drawPath(path);
            p.drawRoundedRect(QRectF(5, 10, 14, 11), 2, 2);
            p.drawLine(12, 6, 12, 12);
            break;
        case CaptureTool::TYPE_ACCEPT:
            p.drawPolyline(QPolygonF{ { 3, 12.5 }, { 9, 18.5 }, { 21, 5.5 } });
            break;
        case CaptureTool::TYPE_EXIT:
            p.drawLine(4, 4, 20, 20);
            p.drawLine(20, 4, 4, 20);
            break;
        case CaptureTool::TYPE_SCROLL:
            p.drawRoundedRect(QRectF(4, 2, 16, 20), 3, 3);
            p.drawLine(12, 6, 12, 17);
            p.drawPolyline(QPolygonF{ { 8, 13 }, { 12, 17 }, { 16, 13 } });
            break;
        case CaptureTool::TYPE_TRANSLATE:
            p.drawLine(2, 6, 14, 6);
            p.drawLine(8, 3, 8, 6);
            path.moveTo(12, 6);
            path.quadTo(10, 14, 3, 17);
            path.moveTo(5, 9);
            path.quadTo(7, 13, 10, 15);
            p.drawPath(path);
            p.drawPolyline(QPolygonF{ { 12, 21 }, { 17, 9 }, { 22, 21 } });
            p.drawLine(14, 17, 20, 17);
            break;
        case CaptureTool::TYPE_TEXT_OCR:
            for (int i = 0; i < 4; ++i) {
                p.drawPolyline(QPolygonF{ { 3, 8 }, { 3, 3 }, { 8, 3 } });
                p.translate(24, 0);
                p.rotate(90);
            }
            p.drawLine(7, 10, 17, 10);
            p.drawLine(7, 14, 14, 14);
            break;
        case CaptureTool::TYPE_AISEARCH:
            p.setBrush(p.pen().color());
            p.setPen(Qt::NoPen);
            for (auto star : { QRectF(1, 5, 17, 18), QRectF(14, 0, 9, 10) }) {
                p.save();
                p.translate(star.center());
                p.scale(star.width() / 2, star.height() / 2);
                QPainterPath sparkle;
                sparkle.moveTo(0, -1);
                sparkle.cubicTo(.18, -.28, .24, -.2, 1, 0);
                sparkle.cubicTo(.24, .2, .18, .28, 0, 1);
                sparkle.cubicTo(-.18, .28, -.24, .2, -1, 0);
                sparkle.cubicTo(-.24, -.2, -.18, -.28, 0, -1);
                p.drawPath(sparkle);
                p.restore();
            }
            break;
        default:
            return false;
    }
    return true;
}

void CaptureToolButton::paintEvent(QPaintEvent* event)
{
    const auto& theme = UiTheme::instance();
    if (!m_inToolbar) {
        // The two circular colour selectors in Settings use the same glyphs.
        CaptureButton::paintEvent(event);
    }
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(width() * .5, height() * .5);
    qreal scale = width() / 36.;
    if (m_inToolbar) {
        const qreal hover = m_hover.currentValue().toReal();
        const qreal press = m_press.currentValue().toReal();
        const qreal appear = m_reveal.currentValue().toReal();
        const QColor ink = m_active ? theme.main : theme.toolbarInk;
        const qreal radius = width() * (.46 + .03 * hover - .04 * press);
        p.setPen(Qt::NoPen);
        if (m_active) {
            p.setBrush(theme.toolbarInk);
            p.drawEllipse(QPointF(), radius, radius);
        }
        QColor highlight(ink);
        highlight.setAlpha(qBound(0, qRound(hover * 26 + press * 36), 65));
        p.setBrush(highlight);
        p.drawEllipse(QPointF(), radius, radius);
        scale *= .8 + .2 * appear - .12 * press;
        p.setPen(ink);
    } else {
        p.setPen(foregroundColor());
    }
    p.setBrush(Qt::NoBrush);
    p.scale(scale, scale);
    p.translate(-12, -12);
    drawGlyph(p, m_buttonType);
}

bool CaptureToolButton::event(QEvent* e)
{
    if (m_inToolbar) {
        if (e->type() == QEvent::Enter || e->type() == QEvent::Leave) {
            const bool enter = e->type() == QEvent::Enter;
            UiTheme::transition(m_hover, m_hover.currentValue().toReal(),
                                enter ? 1.0 : 0.0, enter ? 150 : 125, enter);
        }
        if (e->type() == QEvent::MouseButtonPress) {
            UiTheme::transition(m_press, 1.0, 0.0, 255, true);
        }
    }
    return CaptureButton::event(e);
}

void CaptureToolButton::mousePressEvent(QMouseEvent* e)
{
    activateWindow();
    if (e->button() == Qt::LeftButton) {
        emit pressedButtonLeftClick(this);
        emit pressed();
    } else if (e->button() == Qt::RightButton) {
        emit pressedButtonRightClick(this);
        emit pressed();
    }
}

void CaptureToolButton::animatedShow()
{
    if (!isVisible()) {
        show();
        UiTheme::transition(m_reveal, 0, 1, 230, true);
    }
}

CaptureTool* CaptureToolButton::tool() const
{
    return m_tool;
}

void CaptureToolButton::setToolActive(bool active)
{
    m_active = active;
    update();
}

void CaptureToolButton::setInToolbar()
{
    m_inToolbar = true;
    clearMask();
    setGraphicsEffect(nullptr);
    setStyleSheet("CaptureToolButton{background:transparent;border:none;padding:0;}");
}

static std::map<CaptureTool::Type, int> buttonTypeOrder
{
    { CaptureTool::TYPE_PENCIL, 0 }, { CaptureTool::TYPE_DRAWER, 1 },
      { CaptureTool::TYPE_ARROW, 2 }, { CaptureTool::TYPE_SELECTION, 3 },
      { CaptureTool::TYPE_RECTANGLE, 4 }, { CaptureTool::TYPE_CIRCLE, 5 },
      { CaptureTool::TYPE_MARKER, 6 }, { CaptureTool::TYPE_TEXT, 7 },
      { CaptureTool::TYPE_PIXELATE, 8 }, { CaptureTool::TYPE_INVERT, 9 },
      { CaptureTool::TYPE_CIRCLECOUNT, 10 },
      { CaptureTool::TYPE_MOVESELECTION, 12 }, { CaptureTool::TYPE_UNDO, 13 },
      { CaptureTool::TYPE_REDO, 14 },       { CaptureTool::TYPE_COPY, 15 },
      { CaptureTool::TYPE_SAVE, 16 },
#ifdef ENABLE_IMGUR
      { CaptureTool::TYPE_IMAGEUPLOADER, 17 },
#endif
      { CaptureTool::TYPE_AISEARCH, 17 },
      { CaptureTool::TYPE_ACCEPT, 18 },
#if !defined(Q_OS_MACOS)
      { CaptureTool::TYPE_OPEN_APP, 19 }, { CaptureTool::TYPE_EXIT, 20 },
      { CaptureTool::TYPE_PIN, 21 }, { CaptureTool::TYPE_HANGROPE, 24 },
      { CaptureTool::TYPE_SCROLL, 23 },
      { CaptureTool::TYPE_TRANSLATE, 24 },
#else
      { CaptureTool::TYPE_EXIT, 19 }, { CaptureTool::TYPE_PIN, 20 },
      { CaptureTool::TYPE_HANGROPE, 24 },
#endif

      { CaptureTool::TYPE_SIZEINCREASE, 22 },
      { CaptureTool::TYPE_SIZEDECREASE, 23 },
      { CaptureTool::TYPE_TEXT_OCR, 25 },
};

int CaptureToolButton::getPriorityByButton(CaptureTool::Type b)
{
    auto it = buttonTypeOrder.find(b);
    return it == buttonTypeOrder.cend() ? (int)buttonTypeOrder.size()
                                        : it->second;
}

QList<CaptureTool::Type> CaptureToolButton::iterableButtonTypes = {
    CaptureTool::TYPE_PENCIL,        CaptureTool::TYPE_DRAWER,
    CaptureTool::TYPE_ARROW,         CaptureTool::TYPE_SELECTION,
    CaptureTool::TYPE_RECTANGLE,     CaptureTool::TYPE_CIRCLE,
    CaptureTool::TYPE_MARKER,        CaptureTool::TYPE_TEXT,
    CaptureTool::TYPE_CIRCLECOUNT,   CaptureTool::TYPE_PIXELATE,
    CaptureTool::TYPE_INVERT,        CaptureTool::TYPE_MOVESELECTION,
    CaptureTool::TYPE_UNDO,          CaptureTool::TYPE_REDO,
    CaptureTool::TYPE_COPY,          CaptureTool::TYPE_SAVE,
    CaptureTool::TYPE_AISEARCH,
    CaptureTool::TYPE_EXIT,
#ifdef ENABLE_IMGUR
    CaptureTool::TYPE_IMAGEUPLOADER,
#endif
#if !defined(Q_OS_MACOS)
    CaptureTool::TYPE_OPEN_APP,
#endif
    CaptureTool::TYPE_PIN,           CaptureTool::TYPE_HANGROPE,
    CaptureTool::TYPE_SCROLL,        CaptureTool::TYPE_TRANSLATE,
    CaptureTool::TYPE_TEXT_OCR,
    CaptureTool::TYPE_SIZEINCREASE,
    CaptureTool::TYPE_SIZEDECREASE,  CaptureTool::TYPE_ACCEPT,
};
