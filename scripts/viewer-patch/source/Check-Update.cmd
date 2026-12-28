@echo off
setlocal
cd /d "%~dp0"
title Moonlight Viewer+ - GitHub source check
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -File "%~dp0Check-Update.ps1"
pause
