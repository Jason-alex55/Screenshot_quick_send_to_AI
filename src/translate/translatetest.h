// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QStringList>

namespace translate {

// Runs inside AIShot.exe --ocr-test (no desktop needed beyond a QGui app for
// font rendering). Returns the number of failed checks.
int runOcrSelfTest(QStringList* report);

// --translate-test: language detection, direction planning, reading order,
// ring background sampling, layout and render model, cache. Then, when the
// models are installed, real translation of all four directions.
int runTranslateSelfTest(QStringList* report);

// Resolves the model directory: AISHOT_MODELS_DIR, else the config value, else
// <AppDataLocation>/models. Also used by the runtime UI.
QString modelsRootDir();

} // namespace translate
