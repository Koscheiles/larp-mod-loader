@echo off
setlocal enabledelayedexpansion
title LARP Mod Loader + GTA 6 Benchmark - Quick Installer
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" %*
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" (
    echo.
    pause
    exit /b %RC%
)
rem Keep window open when double-clicked from Explorer with no arguments
if "%~1"=="" (
    echo !cmdcmdline! | find /i "/c" >nul && pause
)
exit /b 0
