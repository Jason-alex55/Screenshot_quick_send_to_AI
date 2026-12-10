@echo off
setlocal
cd /d "%~dp0"

rem One-shot Release build for AIShot on Windows.
rem Prerequisites: Visual Studio 2022 (Desktop C++ / Build Tools) + Qt 6.9.3
rem msvc2022_64 + CMake 3.22+. WebView2 headers/libs are vendored in external/.

set "QT_PREFIX=C:\Qt\6.9.3\msvc2022_64"

if not exist "%QT_PREFIX%\lib\cmake\Qt6\Qt6Config.cmake" (
    echo [ERROR] Qt 6.9.3 msvc2022_64 not found at:
    echo         %QT_PREFIX%
    echo         Install it, or edit QT_PREFIX at the top of this script.
    exit /b 1
)

rem Prefer the CMake that ships with VS Build Tools: it is the version the
rem project is known to build with (3.31). A newer CMake from PATH (4.x) rejects
rem FetchContent_Populate(name) in CMakeLists.txt under policy CMP0169.
set "CMAKE=C:\Program Files\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if not exist "%CMAKE%" set "CMAKE=cmake"
where cmake >nul 2>nul
if errorlevel 1 if "%CMAKE%"=="cmake" (
    echo [ERROR] cmake not found: neither in the VS Build Tools tree nor in PATH.
    exit /b 1
)
if not exist "%CMAKE%" if "%CMAKE%"=="cmake" (
    echo [ERROR] cmake not found.
    exit /b 1
)

rem The VS generator does not need vcvars, but it does need the MSVC toolset.
"%CMAKE%" -S . -B build -G "Visual Studio 17 2022" -A x64 ^
    -DCMAKE_PREFIX_PATH=%QT_PREFIX% ^
    -DDISABLE_UPDATE_CHECKER=ON -DUSE_MP=ON -DUSE_BUNDLED_KDSINGLEAPPLICATION=ON
if errorlevel 1 (
    echo [ERROR] configure failed
    exit /b 1
)

"%CMAKE%" --build build --config Release --target flameshot
if errorlevel 1 (
    echo [ERROR] build failed
    exit /b 1
)

echo.
echo [OK] build\src\Release\AIShot.exe
echo      Copy translations next to the exe, or new UI strings show in English:
echo      build\src\Release\translations\*.qm
endlocal
