@echo off
setlocal enabledelayedexpansion
title GTA 6 Loading Freecam Benchmark (larp-mod-loader)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0run-benchmark.ps1" %*
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" (
    echo.
    pause
    exit /b %RC%
)
rem If double-clicked from Explorer (no args and invoked via cmd /c), keep summary table visible
if "%~1"=="" (
    echo !cmdcmdline! | find /i "/c" >nul && pause
)
exit /b 0
