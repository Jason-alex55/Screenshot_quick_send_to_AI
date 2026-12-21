// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

// CTranslate2 is linked with /DELAYLOAD:ctranslate2.dll so AIShot.exe can
// start without the local-translation runtime installed. The first call into
// CTranslate2 lands here: load the DLL from <modelsRoot>/runtime, the folder
// populated by the downloadable "本地翻译基础组件".
//
// libiomp5md.dll is preloaded from the same folder explicitly: relying on the
// loader to look beside ctranslate2.dll for its OpenMP dependency failed with
// ERROR_MOD_NOT_FOUND inside the delay-load hook (while a fresh process could
// load the same path). Loading libiomp5md first makes ctranslate2.dll resolve
// cleanly. When no downloaded runtime exists the hook declines and the default
// loader looks next to the exe (development builds copy the DLLs there), so
// tests and local builds keep working.

#include "modelruntime.h"

#ifdef Q_OS_WIN

#include <QFileInfo>

#include <windows.h>
#include <delayimp.h>

namespace {

FARPROC WINAPI aishotDelayLoadNotify(unsigned notify, PDelayLoadInfo info)
{
    if (notify != dliNotePreLoadLibrary || info == nullptr ||
        info->szDll == nullptr) {
        return nullptr;
    }
    if (_stricmp(info->szDll, "ctranslate2.dll") != 0) {
        return nullptr;
    }
    const QString path =
      translate::runtimeLibraryPath(QStringLiteral("ctranslate2.dll"));
    if (!QFileInfo::exists(path)) {
        return nullptr;
    }
    const QString ompPath =
      translate::runtimeLibraryPath(QStringLiteral("libiomp5md.dll"));
    if (QFileInfo::exists(ompPath)) {
        HMODULE omp = LoadLibraryExW(reinterpret_cast<LPCWSTR>(ompPath.utf16()),
                                     nullptr,
                                     LOAD_WITH_ALTERED_SEARCH_PATH);
        if (omp == nullptr) {
            return nullptr;
        }
    }
    HMODULE module = LoadLibraryExW(
      reinterpret_cast<LPCWSTR>(path.utf16()),
      nullptr,
      LOAD_WITH_ALTERED_SEARCH_PATH);
    return reinterpret_cast<FARPROC>(module);
}

} // namespace

extern "C" const PfnDliHook __pfnDliNotifyHook2 = aishotDelayLoadNotify;

#endif // Q_OS_WIN
