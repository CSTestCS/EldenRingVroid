@echo off
rem Drag an exported .ervroid.zip onto this file, or run it and pick the zip.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install\Install-Avatar.ps1" -Package "%~1"
pause
