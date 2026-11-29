@echo off
setlocal
rem One-click build. Double-click this file, or: build.bat [run]
rem Needs "Build Tools for Visual Studio 2022" with the C++ workload.
cd /d "%~dp0"

if not defined OUTNAME set OUTNAME=out
set OUT=%~dp0%OUTNAME%
if not exist "%OUT%" mkdir "%OUT%"
if not exist tmp mkdir tmp
set TMP=%~dp0tmp
set TEMP=%~dp0tmp

set VCVARS=
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat
if not exist "%VCVARS%" (
  echo ERROR: Visual Studio C++ toolchain not found.
  echo        Install "Build Tools for Visual Studio" with the C++ workload.
  exit /b 1
)
call "%VCVARS%" >nul

if not defined ARK_AUTHOR set ARK_AUTHOR=Nhwt666

> build_tag.h echo #pragma once
>> build_tag.h echo #define ARK_BUILD "%OUTNAME%"
>> build_tag.h echo #define ARK_AUTHOR "%ARK_AUTHOR%"

echo building the DLL...
cl /O2 /EHa /MT /nologo /W3 arkmod_stealth.cpp /link user32.lib gdi32.lib advapi32.lib /DLL /OUT:"%OUT%\ArkMod.dll"
if errorlevel 1 goto fail

rem single-file build: the DLL rides inside the exe as RCDATA 101
echo embedding the DLL into the exe...
( echo 101 RCDATA "ArkMod.dll" ) > "%OUT%\payload.rc"
rc /nologo /fo "%OUT%\payload.res" "%OUT%\payload.rc"
if errorlevel 1 goto fail

echo building the launcher...
cl /O2 /EHa /MT /nologo /W3 launcher2.cpp /link user32.lib gdi32.lib psapi.lib advapi32.lib shell32.lib comdlg32.lib /SUBSYSTEM:CONSOLE /MANIFEST:EMBED /MANIFESTINPUT:"%~dp0launcher.manifest" "%OUT%\payload.res" /OUT:"%OUT%\Ark Mod.exe"
if errorlevel 1 goto fail

echo.
echo   built : "%OUT%\Ark Mod.exe"
echo   ship  : that one file, nothing else is needed
echo   run   : "%OUT%\Ark Mod.exe"      (or: build.bat run)
echo.
if /i "%~1"=="run" (
  start "" "%OUT%\Ark Mod.exe"
  goto :eof
)
if "%~1"=="" pause
goto :eof

:fail
echo.
echo BUILD FAILED - see the error above.
if "%~1"=="" pause
exit /b 1
