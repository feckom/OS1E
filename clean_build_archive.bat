@echo off
setlocal
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\clean_build_archive.ps1"
exit /b %ERRORLEVEL%
