@echo off
rem Build AliasBrowser.aux2 (requires Visual Studio 2022 with "Desktop development with C++")
rem Usage: build.bat        -> build\AliasBrowser.aux2
rem        build.bat test   -> also builds build\harness.exe (test host)
setlocal enabledelayedexpansion
cd /d "%~dp0"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
  echo Visual Studio C++ build tools not found.
  exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

if not exist build mkdir build
cl /nologo /utf-8 /std:c++17 /O2 /MT /EHsc /W3 /LD /DNDEBUG /Isdk src\AliasBrowser.cpp /Fobuild\ /Fdbuild\ /Febuild\AliasBrowser.dll /link /MANIFEST:EMBED /MANIFESTUAC:NO || exit /b 1
copy /y build\AliasBrowser.dll build\AliasBrowser.aux2 >nul

if "%1"=="test" (
  cl /nologo /utf-8 /std:c++17 /EHsc /W3 /Isdk test\harness.cpp /Fobuild\ /Febuild\harness.exe /link user32.lib gdi32.lib ole32.lib || exit /b 1
)
echo Build OK: build\AliasBrowser.aux2
