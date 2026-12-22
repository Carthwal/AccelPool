@echo off
setlocal
cd /d "%~dp0" || exit /b 1
set "APP=bin\accelpool.exe"
if exist "build\Release\accelpool.exe" set "APP=build\Release\accelpool.exe"
if not exist "%APP%" (
  echo AccelPool was not found. Extract the full ZIP or run build.cmd first.
  pause
  exit /b 1
)
if /i "%~1"=="menu" (
  "%APP%" menu
) else (
  "%APP%" auto
  if errorlevel 1 (
    pause
    exit /b 1
  )
)
exit /b %errorlevel%
