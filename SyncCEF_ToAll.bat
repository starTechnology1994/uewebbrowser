@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0backup\SyncCEF_ToAll.ps1" %*
pause
