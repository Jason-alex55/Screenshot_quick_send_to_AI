// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "buttonhandler.h"
#include "glasssurface.h"
#include "utils/uitheme.h"
#include <QElapsedTimer>
#include <QPainter>
#include <QTimer>

// A non-interactive footer on the existing capture strip. Only this small
// area repaints while the worker is busy.
class ToolbarActivity final : public QWidget
{
public:
    explicit ToolbarActivity(QWidget* parent)
      : QWidget(parent)
    {
        hide();
        setAttribute(Qt::WA_TransparentForMouseEvents);
        auto f = font();
        f.setPixelSize(13);
        f.setWeight(QFont::Medium);
        setFont(f);
        m_frame.setInterval(33);
        connect(&m_frame, &QTimer::timeout, this, [this] { update(); });
        connect(&UiTheme::instance(), &UiTheme::changed, this, [this] { update(); });
    }

    bool active() const { return !m_text.isEmpty(); }

    void setMessage(const QString& text, bool busy)
    {
        m_text = text;
        m_busy = busy;
        setAccessibleName(text);
        animate();
        update();
    }

protected:
    void showEvent(QShowEvent*) override { animate(); }
    void hideEvent(QHideEvent*) override { m_frame.stop(); }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto ink = UiTheme::instance().toolbarInk;
        const auto fm = fontMetrics();
        const auto caption = fm.elidedText(m_text, Qt::ElideRight, qMax(0, width() - 32));
        const int labelWidth = fm.horizontalAdvance(caption);
        const int start = (width() - labelWidth - 24) / 2;
        const auto center = QPointF(start + 8, height() / 2.);
        QColor faint(ink);
        faint.setAlpha(40);
        p.setPen(QPen(faint, 1));
        p.drawLine(6, 0, width() - 6, 0);
        if (m_busy) {
            const QRectF circle(center.x() - 6, center.y() - 6, 12, 12);
            p.setPen(QPen(faint, 2));
            p.drawEllipse(circle);
            p.setPen(QPen(ink, 2, Qt::SolidLine, Qt::RoundCap));
            const int angle = m_frame.isActive() ? int(m_clock.elapsed() % 960) * 6 : 0;
            p.drawArc(circle, 90 * 16 - angle, -105 * 16);
        } else {
            p.setPen(QPen(ink, 1.5));
            p.drawEllipse(center, 7, 7);
            p.drawText(QRectF(center.x() - 7, center.y() - 8, 14, 16), Qt::AlignCenter, "!");
        }
        p.setPen(ink);
        p.drawText(QRect(start + 24, 0, labelWidth + 4, height()),
                   Qt::AlignLeft | Qt::AlignVCenter, caption);
    }

private:
    void animate()
    {
        if (isVisible() && m_busy && UiTheme::animationsEnabled()) {
            if (!m_frame.isActive()) {
                m_clock.start();
                m_frame.start();
            }
        } else {
            m_frame.stop();
        }
    }

    QTimer m_frame;
    QElapsedTimer m_clock;
    QString m_text;
    bool m_busy = false;
};

namespace {
struct Grid
{
    int columns = 0;
    QList<int> rows;
};

Grid layoutRows(int count, int maxColumns)
{
    const auto divideUp = [](int n, int d) { return (n + d - 1) / d; };
    Grid grid;
    for (int index = 0; index < count;) {
        const int remaining = count - index;
        const int rows = divideUp(remaining, maxColumns);
        const int cells = divideUp(remaining, rows);
        grid.rows.append(cells);
        grid.columns = qMax(grid.columns, cells);
        index += cells;
    }
    return grid;
}
} // namespace

ButtonHandler::ButtonHandler(const QVector<CaptureToolButton*>& buttons,
                             QObject* parent)
  : QObject(parent)
{
    setButtons(buttons);
}

ButtonHandler::ButtonHandler(QObject* parent)
  : QObject(parent)
{}

void ButtonHandler::setButtons(const QVector<CaptureToolButton*>& buttons,
                               const QPixmap& backdrop)
{
    qDeleteAll(m_vectorButtons);
    delete m_toolbar;
    m_toolbar = nullptr;
    m_activity = nullptr;
    m_toolRect = {};
    m_buttonsAreInside = false;
    m_vectorButtons = buttons;
    if (buttons.isEmpty()) {
        return;
    }

    // Siblings keep CaptureWidget's existing mouse filters and tool shortcuts.
    auto* parent = buttons.first()->parentWidget();
    m_toolbar = new GlassSurface(parent, GlassSurface::Role::Toolbar);
    m_toolbar->setBackdrop(backdrop);
    m_toolbar->setObjectName("captureStrip");
    m_toolbar->setAttribute(Qt::WA_NoMousePropagation);
    m_toolbar->setCursor(Qt::ArrowCursor);
    m_toolbar->hide();
    m_activity = new ToolbarActivity(m_toolbar);
    for (auto* button : buttons) {
        button->setInToolbar();
        button->hide();
    }
}

void ButtonHandler::hide()
{
    if (m_toolbar) {
        m_toolbar->hide();
    }
    for (auto* button : m_vectorButtons) {
        button->hide();
    }
}

void ButtonHandler::show()
{
    if (m_toolRect.isEmpty() || isVisible()) {
        return;
    }
    m_toolbar->show();
    m_toolbar->raise();
    for (auto* button : m_vectorButtons) {
        button->raise();
        button->animatedShow();
    }
}

bool ButtonHandler::isVisible() const
{
    return m_toolbar && m_toolbar->isVisible();
}

bool ButtonHandler::buttonsAreInside() const
{
    return m_buttonsAreInside;
}

size_t ButtonHandler::size() const
{
    return m_vectorButtons.size();
}

bool ButtonHandler::setActivity(const QString& text, bool busy)
{
    if (!m_activity) {
        return false;
    }
    const bool resize = m_activity->active() != !text.isEmpty();
    m_activity->setMessage(text, busy);
    m_toolbar->setToolTip(busy ? QString() : text);
    return resize;
}

void ButtonHandler::updatePosition(const QRect& selection)
{
    // One surface and one spacing rule for the entire configured list.
    constexpr int inset = 9;
    constexpr int gap = 4;
    constexpr int clearance = 10;
    const int count = m_vectorButtons.size();
    const int side = count ? m_vectorButtons.first()->width() : 0;
    const int pitch = side + gap;
    const int padding = 2 * inset - gap;
    const QRect screen = screenArea(selection);
    const QRect area = screen.adjusted(6, 6, -6, -6);
    auto capacity = [&](int length) { return (length - padding) / pitch; };
    const int maxColumns = capacity(area.width());
    // Never lose a tool to make space for the activity row.
    const int extra = m_activity && m_activity->active() &&
                        maxColumns * capacity(area.height() - 29) >= count ? 29 : 0;
    const int minWidth = extra ? qMin(216, area.width()) : 0;
    const int maxRows = capacity(area.height() - extra);
    m_buttonsAreInside = false;
    if (count == 0 || maxColumns <= 0 || maxRows <= 0 ||
        maxColumns * maxRows < count) {
        m_toolRect = {};
        hide();
        return;
    }

    auto grid = layoutRows(count, maxColumns);
    auto extent = [&](int cells) { return cells * pitch + padding; };
    auto centered = [](int center, int start, int end, int length) {
        return qBound(start, center - length / 2, end - length + 1);
    };
    auto stripWidth = [&] { return qMax(minWidth, extent(grid.columns)); };
    auto stripHeight = [&] { return extent(grid.rows.size()) + extra; };
    const QRect visible = selection.intersected(screen);
    int x = centered(visible.center().x(), area.left(), area.right(),
                     stripWidth());
    int y = selection.bottom() + 1 + clearance;
    if (y + stripHeight() - 1 > area.bottom()) {
        y = selection.top() - clearance - stripHeight();
    }
    if (y < area.top()) {
        // A tall selection can still leave a clear strip on either side.
        const int left = selection.left() - area.left() - clearance;
        const int right = area.right() - selection.right() - clearance;
        const int available = capacity(qMax(left, right));
        if (available > 0 && available * maxRows >= count && qMax(left, right) >= minWidth) {
            grid = layoutRows(count, available);
            x = right >= left ? selection.right() + 1 + clearance
                              : selection.left() - clearance - stripWidth();
            y = centered(visible.center().y(), area.top(), area.bottom(), stripHeight());
        } else {
            // Leave a line below the strip for the selection dimensions,
            // even when every available button has been enabled.
            const int bottom = qMin(visible.bottom(), area.bottom());
            const int reserve = m_toolbar->fontMetrics().height() + 2 * clearance;
            y = qMax(area.top(), bottom + 1 - reserve - stripHeight());
        }
    }

    m_toolRect = QRect(x, y, stripWidth(), stripHeight());
    m_buttonsAreInside = m_toolRect.intersects(selection);
    m_toolbar->setGeometry(m_toolRect);
    if (extra) {
        m_activity->setGeometry(inset, stripHeight() - extra - 5,
                                stripWidth() - 2 * inset, extra);
    }
    m_activity->setVisible(extra > 0);
    int index = 0;
    for (int row = 0; row < grid.rows.size(); ++row) {
        const int cells = grid.rows.at(row);
        const int offset = (stripWidth() - extent(cells)) / 2;
        for (int col = 0; col < cells; ++col) {
            m_vectorButtons.at(index++)->move(x + inset + offset + col * pitch,
                                               y + inset + row * pitch);
        }
    }
}

QRect ButtonHandler::screenArea(const QRect& selection) const
{
    QRect best;
    int overlap = 0;
    for (const auto& area : m_screenRegions) {
        const auto part = selection.intersected(area);
        if (part.width() * part.height() > overlap) {
            best = area;
            overlap = part.width() * part.height();
        }
    }
    return best;
}

QRegion ButtonHandler::toolRegion() const
{
    return QRegion(m_toolRect);
}

bool ButtonHandler::contains(const QPoint& p) const
{
    return m_toolRect.contains(p);
}

void ButtonHandler::updateScreenRegions(const QVector<QRect>& rects)
{
    m_screenRegions = rects;
}

void ButtonHandler::updateScreenRegions(const QRect& rect)
{
    m_screenRegions = { rect };
}
