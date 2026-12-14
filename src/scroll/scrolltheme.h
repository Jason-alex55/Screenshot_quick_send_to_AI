// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

// The scroll capture surfaces take their colours from the same two settings the rest
// of the interface uses (Settings -> Interface colours): the UI colour is the accent,
// the contrast colour is the panel background. Nothing here hardcodes a dark grey -
// that is why the control bar used to look like a stranger next to the toolbar.
//
// One place for it, because four widgets need to agree: the control bar, the region
// frame, the result window and the zoom view inside it.

#include <QColor>
#include <QSize>
#include <QString>

namespace scroll {

// Settings -> 界面配色: 主题色 (buttons, frames, accents) and 对比色 (panels).
QColor accentColor();
QColor panelColor();

// Readable text on top of `background`, the same rule the settings window uses.
QString foregroundFor(const QColor& background);
QString rgba(const QColor& color, int alpha);

// The accent, as it is drawn around the captured region.
QColor ringColor();

// Style sheets for the two windows, built from the colours above.
QString barStylesheet();
QString resultStylesheet();

// The preview box: the whole picture scaled into `box`, aspect preserved.
//
// This is the shape of the capture, not a window into it: a short shot fills the box
// and looks like a screenshot, a 30,000 row one becomes a thin vertical strip while
// the box keeps its height. Reading the growth curve off the preview is the point -
// cropping it to the last screenful (what it used to do) showed a constant shape and
// told the user nothing.
QSize fittedSize(const QSize& image, const QSize& box);

} // namespace scroll
