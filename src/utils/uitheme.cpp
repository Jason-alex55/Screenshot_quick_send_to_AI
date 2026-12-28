// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors


#include "uitheme.h"
#include "confighandler.h"

#include <QApplication>
#include <QPalette>
#include <QMenu>
#include <QPainterPath>
#include <QPointer>
#include <QStyleHints>
#include <QTimer>
#include <QWidget>
#include <QVariantAnimation>
#include <cmath>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {
double luminance(QColor color)
{
    const auto linear = [](double v) {
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) +
           0.0722 * linear(color.blueF());
}
}

UiTheme& UiTheme::instance()
{
    static QPointer<UiTheme> theme;
    if (!theme) {
        theme = new UiTheme(qApp);
        theme->reload();
    }
    return *theme;
}

UiTheme::UiTheme(QObject* parent)
  : QObject(parent)
{
    connect(ConfigHandler::getInstance(), &ConfigHandler::fileChanged,
            this, &UiTheme::reload);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    // Qt updates the system palette after announcing a scheme change.
    connect(qApp->styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        QTimer::singleShot(0, this, [this] {
            main = {};
            reload();
        });
    });
#endif
}

double UiTheme::contrastRatio(QColor a, QColor b)
{
    const double x = luminance(a) + 0.05;
    const double y = luminance(b) + 0.05;
    return qMax(x, y) / qMin(x, y);
}

QColor UiTheme::ink(QColor background, QColor preferred)
{
    if (preferred.isValid() && contrastRatio(background, preferred) >= 4.5) {
        return preferred;
    }
    return luminance(background) > 0.179 ? Qt::black : Qt::white;
}

QColor UiTheme::toolInk(QColor background, QColor preferred)
{
    // Preserve the chosen pair for non-text symbols. When two colours are
    // too close, adjust the displayed ink gradually, keeping its hue.
    if (contrastRatio(background, preferred) >= 3.0) {
        return preferred;
    }
    const QColor target = ink(background);
    for (int step = 1; step < 20; ++step) {
        const auto candidate = blend(preferred, target, step * .05);
        if (contrastRatio(background, candidate) >= 3.2) {
            return candidate;
        }
    }
    return target;
}

QColor UiTheme::blend(QColor base, QColor tint, qreal weight)
{
    return QColor::fromRgbF(base.redF() * (1 - weight) + tint.redF() * weight,
                            base.greenF() * (1 - weight) + tint.greenF() * weight,
                            base.blueF() * (1 - weight) + tint.blueF() * weight);
}

bool UiTheme::animationsEnabled()
{
#ifdef Q_OS_WIN
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) {
        return enabled;
    }
#endif
    return QApplication::isEffectEnabled(Qt::UI_AnimateMenu);
}

void UiTheme::transition(QVariantAnimation& motion, qreal from, qreal to,
                         int milliseconds, bool spring)
{
    motion.stop();
    const bool animate = !qFuzzyCompare(from + 1, to + 1) && animationsEnabled();
    QEasingCurve curve(spring ? QEasingCurve::OutBack : QEasingCurve::OutCubic);
    if (spring) {
        curve.setOvershoot(1.18);
    }
    motion.setEasingCurve(curve);
    motion.setDuration(animate ? milliseconds : 0);
    motion.setStartValue(from);
    motion.setEndValue(to);
    motion.start();
}

void UiTheme::reload()
{
    ConfigHandler config;
    const auto mode = config.uiTheme();
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    const bool systemDark = qApp->styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#else
    const bool systemDark = qApp->palette().window().color().lightness() < 128;
#endif
    const bool useDark = mode == "dark" || (mode != "light" && systemDark);
    if (useDark == dark && main == config.uiColor() &&
        contrast == config.contrastUiColor()) {
        return;
    }
    dark = useDark;
    main = config.uiColor();
    contrast = config.contrastUiColor();
    onMain = ink(main, contrast);
    toolbarInk = toolInk(main, contrast);
    onContrast = ink(contrast);
    canvas = dark ? QColor("#101013") : QColor("#F2F2F7");
    panel = dark ? QColor("#1C1C1E") : QColor("#FFFFFF");
    text = dark ? QColor("#F5F5F7") : QColor("#19191D");
    muted = dark ? QColor("#B6B6BE") : QColor("#63636C");
    border = dark ? QColor("#39393E") : QColor("#DEDEE4");
    hover = blend(panel, text, dark ? 0.10 : 0.055);
    // Derive a visible focus ring even for white-on-white or black-on-black.
    accent = main;
    for (int i = 0; i < 12 && contrastRatio(panel, accent) < 3.0; ++i) {
        accent = blend(accent, text, 0.12);
    }
    onAccent = ink(accent, contrast);

    QPalette pal;
    pal.setColor(QPalette::Window, canvas);
    pal.setColor(QPalette::Base, panel);
    pal.setColor(QPalette::AlternateBase, hover);
    pal.setColor(QPalette::Button, panel);
    pal.setColor(QPalette::Light, blend(panel, Qt::white, 0.1));
    pal.setColor(QPalette::Midlight, hover);
    pal.setColor(QPalette::Mid, border);
    pal.setColor(QPalette::Dark, muted);
    pal.setColor(QPalette::Highlight, accent);
    pal.setColor(QPalette::HighlightedText, onAccent);
    pal.setColor(QPalette::ToolTipBase, panel);
    pal.setColor(QPalette::ToolTipText, text);
    pal.setColor(QPalette::PlaceholderText, muted);
    pal.setColor(QPalette::Link, accent);
    for (auto role : { QPalette::WindowText, QPalette::Text, QPalette::ButtonText }) {
        pal.setColor(role, text);
        pal.setColor(QPalette::Disabled, role, blend(panel, muted, 0.72));
    }
    QApplication::setPalette(pal);
    emit changed();
}

void UiTheme::bindStyle(QWidget* widget, const QString& sheet)
{
    // Qt resolves palette() once while polishing a widget. Regenerate only
    // the affected style sheets, never the embedded browser or its parent.
    auto apply = [this, widget, sheet] {
        QString css = sheet;
        css.replace("palette(window)", canvas.name());
        css.replace("palette(base)", panel.name());
        css.replace("palette(text)", text.name());
        css.replace("palette(window-text)", text.name());
        css.replace("palette(mid)", border.name());
        css.replace("palette(dark)", muted.name());
        css.replace("palette(alternate-base)", hover.name());
        css.replace("palette(highlight)", accent.name());
        css.replace("palette(highlighted-text)", onAccent.name());
        css.replace("%TINT%", blend(panel, main, dark ? .22 : .105).name());
        css.replace("%MAIN%", main.name());
        css.replace("%ON_MAIN%", onMain.name());
        css.replace("%GLYPH%", dark ? "white" : "black");
        widget->setStyleSheet(css);
    };
    connect(this, &UiTheme::changed, widget, apply);
    apply();
}

void UiTheme::bindMenu(QMenu* menu)
{
    // Clip the native popup instead of making the popup window translucent.
    menu->installEventFilter(this);
    const auto apply = [this, menu] { menu->setStyleSheet(menuStyle()); };
    connect(this, &UiTheme::changed, menu, apply);
    apply();
}

bool UiTheme::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Resize || event->type() == QEvent::Show) {
        if (auto* menu = qobject_cast<QMenu*>(watched)) {
            QPainterPath path;
            path.addRoundedRect(QRectF(menu->rect()), 19, 19);
            menu->setMask(QRegion(path.toFillPolygon().toPolygon()));
        }
    }
    return false;
}

QString UiTheme::menuStyle() const
{
    return QStringLiteral(
      "QMenu{font-size:10.5pt;background:%1;color:%2;border:1px solid %3;border-radius:19px;padding:7px;}"
      "QMenu::item{padding:9px 24px 9px 32px;border-radius:13px;}"
      "QMenu::item:selected{background:%4;color:%5;}"
      "QMenu::item:disabled{color:%6;}"
      "QMenu::separator{height:1px;background:%3;margin:5px 8px;}"
      "QMenu::icon{padding-left:7px;}")
      .arg(panel.name(), text.name(), border.name(), blend(panel, accent, dark ? 0.30 : 0.14).name(),
           text.name(), muted.name());
}
