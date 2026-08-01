@echo off
setlocal enabledelayedexpansion

set "BACKUP=%~dp0backup\WebNativeBrowser\Source\ThirdParty"
if not exist "%BACKUP%" (
    echo [ERROR] Backup ThirdParty not found: %BACKUP%
    pause
    exit /b 1
)

echo === Sync CEF ThirdParty to all UE projects ===
echo Source: %BACKUP%
echo.

set SUCCESS=0
set FAILED=0

for /d %%D in ("%~dp0UE*_WebNative") do (
    set "TARGET=%%D\Plugins\WebNativeBrowser\Source\ThirdParty"
    set "NAME=%%~nxD"

    echo [!NAME!] Syncing...

    if not exist "!TARGET!" mkdir "!TARGET!"

    robocopy "%BACKUP%" "!TARGET!" /MIR /NP /NDL /NFL /NJH /NJS >nul

    if !ERRORLEVEL! LEQ 7 (
        echo [!NAME!] OK
        set /a SUCCESS+=1
    ) else (
        echo [!NAME!] FAILED (exit code: !ERRORLEVEL!)
        set /a FAILED+=1
    )
)

echo.
echo === Done: %SUCCESS% succeeded, %FAILED% failed ===
pause
