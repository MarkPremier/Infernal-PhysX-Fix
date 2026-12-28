@echo off
if "%~1"=="" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install.ps1"
) else (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install.ps1" -GameDir "%~1"
)
set "code=%errorlevel%"
pause
exit /b %code%
