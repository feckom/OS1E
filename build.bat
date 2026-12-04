@echo off
setlocal
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\build.ps1"
if %ERRORLEVEL% neq 0 (
    echo Build failed with error %ERRORLEVEL%.
    pause
    exit /b %ERRORLEVEL%
)
echo Build succeeded.
