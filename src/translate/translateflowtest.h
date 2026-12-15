// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QStringList>

namespace translate {

// --translate-ui-test: toolbar entry, button icon, settings tab, the window
// flow end to end on synthetic screenshots (OCR -> translate -> overlay ->
// toggle -> copy -> zoom), missing-model error handling and responsiveness.
int runTranslateUiTest(QStringList* report);

// --translate-e2e-test: the acceptance matrix through the real window:
// white pages in Chinese/English/Japanese, dark theme, buttons/menu text, mixed
// scripts, long translations, gradient/complex backgrounds, blurry text, DPI,
// multi-monitor placement, first model load vs preloaded.
int runTranslateE2ETest(QStringList* report);

} // namespace translate
