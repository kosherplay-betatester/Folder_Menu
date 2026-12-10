@echo off
rem Builds bin\FolderMenu.exe (Release, x64). Needs CMake + Visual Studio / Build Tools with MSVC.
setlocal
cd /d "%~dp0"

rem A running resident instance locks the exe; ask it to quit first.
if exist bin\FolderMenu.exe start "" /wait bin\FolderMenu.exe /quit

cmake -S . -B build -A x64 || exit /b 1
cmake --build build --config Release || exit /b 1

for %%F in (bin\FolderMenu.exe) do echo Built %%~fF  (%%~zF bytes)
endlocal
