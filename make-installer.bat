@echo off
rem Builds bin\FolderMenu.exe and then the installer: dist\FolderMenu-Setup-<version>.exe
rem Needs Inno Setup 6 (https://jrsoftware.org/isinfo.php).
setlocal
cd /d "%~dp0"

call "%~dp0build.bat" || exit /b 1

set "ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%ProgramFiles%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%LocalAppData%\Programs\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" (
  echo Inno Setup 6 not found. Install it from https://jrsoftware.org/isinfo.php
  exit /b 1
)

"%ISCC%" /Qp installer\FolderMenu.iss || exit /b 1
echo.
dir /b dist\FolderMenu-Setup-*.exe
