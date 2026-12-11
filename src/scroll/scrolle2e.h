// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

namespace scroll {

// End-to-end check of scroll capture on the real desktop: a module builds its own
// scrollable target window, the session grabs it through the same Win32 path the
// feature uses, and the stitched picture is then decoded band by band to prove the
// content is complete and in order.
//
// What makes this trustworthy is the picture itself: every 6 logical pixels of the
// fake page carries a colour that literally encodes that row's index in the page,
// so "did a row get duplicated or skipped" is a numeric answer, not an opinion.
//
// Returns the number of failed checks (0 = everything passed). The report goes to
// %TEMP%\aishot-scroll-e2e.txt and the same text is logged.
//
// `AISHOT_SCROLL_E2E_SCREEN` selects the monitor by index (default 0). Each run
// covers one monitor, because a session is fixed to one pixel scale by design;
// run it once per screen to cover mixed DPI.
int runScrollE2E();

} // namespace scroll
