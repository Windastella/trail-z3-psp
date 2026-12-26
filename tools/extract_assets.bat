@echo off
rem TRAIL one-click asset extraction for Windows.
rem Put your supported US ROM in the roms folder beside EBOOT.PBP, then
rem double-click this file, or drag your ROM file onto it.
setlocal EnableExtensions EnableDelayedExpansion
set "TOOL_DIR=%~dp0"
set "SCRIPT=%TOOL_DIR%extract_assets.py"
set "EXITCODE=1"

where py >nul 2>nul
if not errorlevel 1 (
  py -3 "%SCRIPT%" %*
  set "EXITCODE=!errorlevel!"
  goto :done
)

where python >nul 2>nul
if not errorlevel 1 (
  python "%SCRIPT%" %*
  set "EXITCODE=!errorlevel!"
  goto :done
)

echo Python 3 is required. Install it from https://www.python.org/downloads/
echo and enable "Add python.exe to PATH" during installation.
echo Then install the modules: python -m pip install pillow pyyaml

:done
if not "!EXITCODE!"=="0" (
  echo.
  echo Asset extraction failed.
)
echo.
pause
endlocal & exit /b !EXITCODE!
