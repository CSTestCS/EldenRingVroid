@echo off
rem Drag the Seamless Co-op zip (from Nexus Mods) onto this file, or run it and pick the zip.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install\Install-SeamlessCoop.ps1" -Package "%~1"
pause
