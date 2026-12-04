@echo off
setlocal
cd /d "%~dp0"
if not exist "%~dp0bin\os1e.exe" (
    call "%~dp0build.bat"
    if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
)
start "" "%~dp0bin\os1e.exe" %*
