// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "scrolltheme.h"

#include "utils/colorutils.h"
#include "utils/confighandler.h"

namespace scroll {

QColor accentColor()
{
    return ConfigHandler().uiColor();
}

QColor panelColor()
{
    return ConfigHandler().contrastUiColor();
}

QString foregroundFor(const QColor& background)
{
    return ColorUtils::colorIsDark(background) ? QStringLiteral("#ffffff")
                                               : QStringLiteral("#14161a");
}

QString rgba(const QColor& color, int alpha)
{
    return QStringLiteral("rgba(%1, %2, %3, %4)")
      .arg(color.red())
      .arg(color.green())
      .arg(color.blue())
      .arg(alpha);
}

QColor ringColor()
{
    // The user's accent, not a private blue: the frame around the region is the one
    // thing that shows what is being captured, and it should look like the rest of the
    // interface. Kept opaque-ish so it reads on top of any page.
    return accentColor();
}

QSize fittedSize(const QSize& image, const QSize& box)
{
    if (image.isEmpty() || box.isEmpty()) {
        return QSize();
    }
    // Integer arithmetic on purpose: this runs on a picture that can be 30,000 rows
    // tall, several times a second, and doubles could round a 1 pixel wide strip down
    // to nothing.
    const qint64 byWidth = qint64(image.height()) * box.width() / image.width();
    if (byWidth <= box.height()) {
        return QSize(box.width(), qMax(1, int(byWidth)));
    }
    const qint64 byHeight = qint64(image.width()) * box.height() / image.height();
    return QSize(qMax(1, int(byHeight)), box.height());
}

namespace {

// Shared bones: panel background, readable text, flat buttons in the accent colour.
QString baseSheet(const QColor& panel, const QColor& accent)
{
    const QString ink = foregroundFor(panel);
    const QString onAccent = foregroundFor(accent);
    const QColor hover =
      ColorUtils::colorIsDark(panel) ? QColor(255, 255, 255) : QColor(0, 0, 0);
    return QStringLiteral(
             "QLabel { color: %1; font-size: 12px; }"
             "QPushButton { color: %2; background: %3; border: 1px solid %4;"
             "  border-radius: 5px; padding: 4px 10px; font-size: 12px; }"
             "QPushButton:hover { background: %5; }"
             "QPushButton:checked { background: %6; color: %7;"
             "  border-color: %6; }"
             "QPushButton:disabled { color: %8; }"
             "QSpinBox { color: %2; background: %9; border: 1px solid %4;"
             "  border-radius: 4px; padding: 1px 2px; font-size: 11px; }")
      .arg(ink,
           ink,
           rgba(hover, 22),
           rgba(hover, 46),
           rgba(hover, 46),
           accent.name(),
           onAccent,
           rgba(QColor(ink), 110),
           rgba(hover, 26));
}

} // namespace

QString barStylesheet()
{
    const QColor panel = panelColor();
    const QColor accent = accentColor();
    const QString ink = foregroundFor(panel);
    return QStringLiteral("QWidget#scrollBar { background: %1; border-radius: 10px; }"
                          "QLabel#scrollTitle { font-weight: 600; font-size: 13px;"
                          "  color: %2; }"
                          "QLabel#scrollStatus { color: %3; }"
                          "QLabel#scrollCaption { color: %4; font-size: 11px; }"
                          "QLabel#scrollPreviewFrame { background: %5;"
                          "  border-radius: 6px; border: 1px solid %6; }")
      .arg(rgba(panel, 240),
           ink,
           rgba(QColor(ink), 205),
           rgba(QColor(ink), 140),
           rgba(ColorUtils::colorIsDark(panel) ? QColor(0, 0, 0)
                                              : QColor(255, 255, 255),
                60),
           rgba(ColorUtils::colorIsDark(panel) ? QColor(255, 255, 255)
                                              : QColor(0, 0, 0),
                38))
      + baseSheet(panel, accent);
}

QString resultStylesheet()
{
    const QColor panel = panelColor();
    return QStringLiteral("QWidget#scrollResult { background: %1; }")
             .arg(panel.name()) +
           baseSheet(panel, accentColor());
}

} // namespace scroll
