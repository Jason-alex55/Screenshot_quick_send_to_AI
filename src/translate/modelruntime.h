// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QString>

namespace translate {

// All local ML data lives under one root:
//   <root>/ocr/                 PP-OCRv5 models (bundled with the installer)
//   <root>/runtime/             ctranslate2.dll + libiomp5md.dll (downloaded)
//   <root>/translation/<dir>/   language models (downloaded per direction)
//
// Resolution order: AISHOT_MODELS_DIR environment variable, the
// translateModelsDir setting, then <AppLocalDataLocation>/models.
QString defaultModelsRoot();
QString modelsRootDir();

QString runtimeDir(const QString& modelsRoot = QString());
QString runtimeLibraryPath(const QString& fileName,
                           const QString& modelsRoot = QString());

// True when the CTranslate2 runtime can be found: either in
// <root>/runtime (the downloadable "本地翻译基础组件") or, for development
// builds, next to AIShot.exe as copied by the aishot_translate_runtime target.
bool localRuntimeInstalled(const QString& modelsRoot = QString());

} // namespace translate
