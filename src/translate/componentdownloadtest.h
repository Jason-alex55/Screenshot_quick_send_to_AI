// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QStringList>

namespace translate {

// --translate-download-test: exercises ComponentStore against the repository
// at AISHOT_TRANSLATE_PACKAGES_URL, using a temporary AISHOT_MODELS_DIR.
int runTranslateDownloadTest(QStringList* reportOut);

} // namespace translate
