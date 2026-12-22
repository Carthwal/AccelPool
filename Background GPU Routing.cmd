@echo off
setlocal
cd /d "%~dp0"
set "router=%~dp0bin\0.6\pool_route.exe"
if not exist "%router%" set "router=%~dp0build\native\Release\pool_route.exe"
if not exist "%router%" (
    echo Missing pool_route.exe. Run build.cmd first.
    pause
    exit /b 1
)
:menu
echo.
echo AccelPool 0.6 - Background GPU routing
echo GTX 1660 SUPER default / RX 580 for eligible light desktop apps
echo Preferences take effect on the next app launch. No apps are closed.
echo.
echo [S] Scan without changes        [L] List managed settings
echo [A] Apply once                  [W] Watch and apply until Ctrl+C
echo [V] Verify GPU selection        [U] Undo all managed settings
echo [M] Measure managed apps 10s    [T] Stop watcher for this session
echo [E] Enable at sign-in           [D] Disable at sign-in and stop
echo [Q] Quit menu
choice /C SLAWVUMTEDQ /N /M "Choose: "
if errorlevel 11 exit /b 0
if errorlevel 10 goto disable
if errorlevel 9 goto enable
if errorlevel 8 goto stop
if errorlevel 7 goto monitor
if errorlevel 6 goto undo
if errorlevel 5 goto verify
if errorlevel 4 goto watch
if errorlevel 3 goto apply
if errorlevel 2 goto status
"%router%" scan
goto menu
:status
"%router%" status
goto menu
:monitor
"%router%" monitor
goto menu
:apply
"%router%" apply
goto menu
:watch
"%router%" watch
goto menu
:stop
"%router%" stop
goto menu
:enable
powershell.exe -NoProfile -File "%~dp0native\Startup.ps1" enable
goto menu
:disable
powershell.exe -NoProfile -File "%~dp0native\Startup.ps1" disable
goto menu
:verify
"%router%" verify
goto menu
:undo
"%router%" undo
goto menu
