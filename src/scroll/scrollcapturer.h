// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

// The Win32 boundary of scroll capture. Everything above this file works in
// "region pixels"; everything below it works in desktop pixels, window handles and
// messages. Keeping the conversion in one place is what stops the mixed-DPI rules
// from leaking into the stitching code.

#include <QImage>
#include <QRect>
#include <QString>

namespace scroll {

// One capture session's region, in the coordinate systems the feature has to keep
// apart:
//
//   logical      global Qt logical coordinates - what the capture overlay, the
//                toolbar and the preview window use
//   physical     desktop pixels - the only space BitBlt, WindowFromPoint and
//                WM_MOUSEWHEEL understand
//   dpr          the region monitor's scale, the bridge between the two
//
// The region is fixed for the whole session: the picture must be captured at one
// pixel scale or the stitched result would need rescaling, which is exactly what
// makes text blurry.
struct CaptureRegion
{
    QRect logical;
    QRect physical;
    qreal dpr{ 1.0 };
    int screenIndex{ -1 };
    QString screenName;

    bool valid() const { return !physical.isEmpty() && dpr > 0; }
};

// Resolves `logicalRect` against the monitors. Fails (with a message the UI can
// show) when the rect leaves every screen or straddles two of them: a session has
// a single pixel scale, and half a picture at 200% next to half at 100% cannot be
// stitched without rescaling content. Nothing here assumes a resolution, a scale
// or a monitor arrangement.
bool resolveRegion(const QRect& logicalRect, CaptureRegion* region, QString* error);

// Grabs exactly region.physical as RGB32. The result is always region.physical
// pixels: same size, same scale, every frame, which is what the matcher relies on.
QImage grabRegion(const CaptureRegion& region);

// Window under the middle of the region. `root` selects the top-level window
// (GA_ROOT) instead of the deepest child. Resolved once per session so a stray
// window of ours cannot receive the scroll input by accident.
quintptr scrollTargetAt(const CaptureRegion& region, bool root);

bool windowExists(quintptr window);

// Posts one wheel notch to `window` with the cursor position of the region centre.
// A successful post only means the message left: whether the target scrolled is
// decided by comparing frames, never by this return value.
bool postWheel(quintptr window, const CaptureRegion& region, int notches);

// Last resort when posting has no effect (some browsers only scroll on real input):
// put the pointer in the region, send a wheel event with SendInput, put the pointer
// back. Temporary by construction - it never grabs or blocks anything.
bool sendWheelWithInput(const CaptureRegion& region, int notches);

// Keeps a window out of screen captures (Windows 10 2004+). Used for the control
// bar, the preview and the region frame so they can never appear in the stitched
// picture even when they have to sit on top of the region.
bool excludeFromCapture(quintptr window);

// Keeps our windows from taking activation away from the application being
// captured, so the target keeps its focus and its scroll position.
bool setNoActivate(quintptr window);

} // namespace scroll
