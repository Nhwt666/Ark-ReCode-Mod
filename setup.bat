@echo off
setlocal
cd /d "%~dp0"
echo ================================================
echo   Ark ReCode mod - setup
echo ================================================
echo.

if exist "C:\Program Files\Ark ReCode\Ark ReCode.exe" (
  echo   game : found at the default path
) else (
  echo   game : not at the default path
  echo          start the game first, then run the mod - it attaches to it
  echo          or pass the path when cold starting:
  echo          "mod\out\Ark Mod.exe" "D:\...\Ark ReCode.exe"
)
echo.

call "%~dp0mod\build.bat" nopause
if errorlevel 1 (
  echo.
  echo SETUP FAILED - build did not finish.
  pause
  exit /b 1
)

echo.
echo   run  : "%~dp0mod\out\Ark Mod.exe"
echo.
if /i "%~1"=="run" (
  start "" "%~dp0mod\out\Ark Mod.exe"
  goto :eof
)
pause
