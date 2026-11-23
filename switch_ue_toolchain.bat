@echo off
cd /d "%~dp0"
title UE Linux Cross-Compile Toolchain Switcher

:menu
cls
echo ============================================
echo    UE Linux Cross-Compile Toolchain Switcher
echo ============================================
echo.
echo    [1] UE 5.1  ---  v20  clang-13.0.1-centos7
echo    [2] UE 5.2  ---  v21  clang-15.0.1-centos7
echo    [3] UE 5.3  ---  v22  clang-16.0.6-centos7
echo    [4] UE 5.4  ---  v22  clang-16.0.6-centos7      (same as 5.3)
echo    [5] UE 5.5  ---  v23  clang-18.1.0-rockylinux8
echo    [6] UE 5.6  ---  v25  clang-18.1.0-rockylinux8
echo    [7] UE 5.7  ---  v26  clang-20.1.8-rockylinux8   (same as 5.8/5.9)
echo    [8] UE 5.8  ---  v26  clang-20.1.8-rockylinux8
echo    [9] UE 5.9  ---  v26  clang-20.1.8-rockylinux8
echo.
echo    [0] Exit
echo ============================================
echo.
set /p choice="Enter number (1-9): "

if "%choice%"=="1" call :switch "v20_clang-13.0.1-centos7" "UE 5.1 (v20)"
if "%choice%"=="2" call :switch "v21_clang-15.0.1-centos7" "UE 5.2 (v21)"
if "%choice%"=="3" call :switch "v22_clang-16.0.6-centos7" "UE 5.3 (v22)"
if "%choice%"=="4" call :switch "v22_clang-16.0.6-centos7" "UE 5.4 (v22)"
if "%choice%"=="5" call :switch "v23_clang-18.1.0-rockylinux8" "UE 5.5 (v23)"
if "%choice%"=="6" call :switch "v25_clang-18.1.0-rockylinux8" "UE 5.6 (v25)"
if "%choice%"=="7" call :switch "v26_clang-20.1.8-rockylinux8" "UE 5.7 (v26)"
if "%choice%"=="8" call :switch "v26_clang-20.1.8-rockylinux8" "UE 5.8 (v26)"
if "%choice%"=="9" call :switch "v26_clang-20.1.8-rockylinux8" "UE 5.9 (v26)"
if "%choice%"=="0" goto :end

echo.
echo [Error] Invalid input, please retry
timeout /t 2 >nul
goto :menu

:switch
set "TOOLCHAIN=%~1"
set "LABEL=%~2"
set "LINUX_MULTIARCH_ROOT=C:\UnrealToolchains\%TOOLCHAIN%"

if not exist "%LINUX_MULTIARCH_ROOT%" (
    echo.
    echo [Error] Toolchain directory not found: %LINUX_MULTIARCH_ROOT%
    echo Please install the toolchain first.
    echo.
    pause
    goto :menu
)

powershell -NoProfile -ExecutionPolicy Bypass -Command "[System.Environment]::SetEnvironmentVariable('LINUX_MULTIARCH_ROOT', '%LINUX_MULTIARCH_ROOT%', 'User'); Write-Host ''; Write-Host '  Switched to %LABEL%' -ForegroundColor Green; Write-Host '  Path: %LINUX_MULTIARCH_ROOT%' -ForegroundColor Gray; Write-Host ''; Write-Host '  Please restart your terminal / IDE for changes to take effect' -ForegroundColor Yellow; Write-Host ''"

pause
goto :menu

:end
exit /b
