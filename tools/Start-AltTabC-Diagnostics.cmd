@echo off
setlocal
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Start-AltTabC-Diagnostics.ps1"
if errorlevel 1 (
    echo AltTabC diagnostics could not be started with administrator privileges.
    pause
    exit /b 1
)
