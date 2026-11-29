@echo off
setlocal
rem Builds and runs the offline native tests (no game required).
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

cl /O2 /MT /nologo /W3 test_trampoline.cpp /link /SUBSYSTEM:CONSOLE /OUT:"%OUT%\test_trampoline.exe"
if errorlevel 1 exit /b 1
cl /O2 /MT /nologo /W3 test_scanner.cpp /link /SUBSYSTEM:CONSOLE /OUT:"%OUT%\test_scanner.exe"
if errorlevel 1 exit /b 1

"%OUT%\test_trampoline.exe"
echo TRAMP_EXIT=%ERRORLEVEL%
"%OUT%\test_scanner.exe"
echo SCAN_EXIT=%ERRORLEVEL%
