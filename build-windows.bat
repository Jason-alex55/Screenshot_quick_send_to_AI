@echo off
setlocal
set "PYTHONUTF8=1"
cd /d "%~dp0"
if defined AISHOT_PYTHON goto run
for /d %%P in ("%LOCALAPPDATA%\Programs\Python\Python3*") do if exist "%%~fP\python.exe" set "AISHOT_PYTHON=%%~fP\python.exe"
if not defined AISHOT_PYTHON set "AISHOT_PYTHON=python"
:run
"%AISHOT_PYTHON%" -B scripts\build_windows.py %*
exit /b %errorlevel%
