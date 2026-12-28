@echo off
if "%~1"=="" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install.ps1" -Uninstall
) else (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install.ps1" -Uninstall -GameDir "%~1"
)
set "code=%errorlevel%"
pause
exit /b %code%
