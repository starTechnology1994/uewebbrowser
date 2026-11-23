@echo off
title UE Package Tool

:: ============================================================
::  UE WebNative Package Script
::  Usage:
::    package_ue.bat 58            Both Win64 + Linux
::    package_ue.bat 58 Win64      Windows only
::    package_ue.bat 58 Linux      Linux only
:: ============================================================

set "VER=%~1"
set "PLATFORM=%~2"

if "%VER%"=="" (
    echo Usage: package_ue.bat ^<version^> [Win64^|Linux]
    echo.
    echo   package_ue.bat 58            Both platforms
    echo   package_ue.bat 58 Win64      Windows only
    echo   package_ue.bat 58 Linux      Linux only
    echo.
    echo   Versions: 51 52 53 54 55 56 57 58 59
    exit /b 1
)

echo %VER%| findstr /r "^5[1-9]$" >nul
if %errorlevel% neq 0 (
    echo [ERROR] Invalid version: %VER%
    echo Valid: 51 52 53 54 55 56 57 58 59
    exit /b 1
)

if not "%PLATFORM%"=="" (
    if /i not "%PLATFORM%"=="Win64" if /i not "%PLATFORM%"=="Linux" (
        echo [ERROR] Unknown platform: %PLATFORM%
        echo Valid: Win64, Linux
        exit /b 1
    )
)

:: UE installation paths (company: 51/52/53/58 on C:, 54/55/56/57 on D:)
if "%VER%"=="51" set "UE_DIR=C:\Program Files\Epic Games\UE_5.1"
if "%VER%"=="52" set "UE_DIR=C:\Program Files\Epic Games\UE_5.2"
if "%VER%"=="53" set "UE_DIR=C:\Program Files\Epic Games\UE_5.3"
if "%VER%"=="54" set "UE_DIR=D:\Program Files\Epic Games\UE_5.4"
if "%VER%"=="55" set "UE_DIR=D:\Program Files\Epic Games\UE_5.5"
if "%VER%"=="56" set "UE_DIR=D:\Program Files\Epic Games\UE_5.6"
if "%VER%"=="57" set "UE_DIR=D:\Program Files\Epic Games\UE_5.7"
if "%VER%"=="58" set "UE_DIR=C:\Program Files\Epic Games\UE_5.8"
if "%VER%"=="59" set "UE_DIR=E:\Program Files\Epic Games\UE_5.9"
set "PROJ_DIR=e:\WebNativeBrowser\UE%VER%_WebNative"
set "PROJ=%PROJ_DIR%\UE%VER%_WebNative.uproject"
set "ARCHIVE=%PROJ_DIR%\Release"
set "UAT=%UE_DIR%\Engine\Build\BatchFiles\RunUAT.bat"

if "%VER%"=="51" set "TOOLCHAIN=v20_clang-13.0.1-centos7"
if "%VER%"=="52" set "TOOLCHAIN=v21_clang-15.0.1-centos7"
if "%VER%"=="53" set "TOOLCHAIN=v22_clang-16.0.6-centos7"
if "%VER%"=="54" set "TOOLCHAIN=v22_clang-16.0.6-centos7"
if "%VER%"=="55" set "TOOLCHAIN=v23_clang-18.1.0-rockylinux8"
if "%VER%"=="56" set "TOOLCHAIN=v25_clang-18.1.0-rockylinux8"
if "%VER%"=="57" set "TOOLCHAIN=v26_clang-20.1.8-rockylinux8"
if "%VER%"=="58" set "TOOLCHAIN=v26_clang-20.1.8-rockylinux8"
if "%VER%"=="59" set "TOOLCHAIN=v26_clang-20.1.8-rockylinux8"

set "LINUX_TOOLCHAIN=C:\UnrealToolchains\%TOOLCHAIN%"

if not exist "%UE_DIR%" (
    echo [ERROR] UE not installed: %UE_DIR%
    exit /b 1
)
if not exist "%PROJ%" (
    echo [ERROR] Project not found: %PROJ%
    exit /b 1
)

set "DO_WIN64=0"
set "DO_LINUX=0"

if "%PLATFORM%"=="" (
    set "DO_WIN64=1"
    set "DO_LINUX=1"
)
if /i "%PLATFORM%"=="Win64" set "DO_WIN64=1"
if /i "%PLATFORM%"=="Linux" set "DO_LINUX=1"

echo.
echo ============================================
echo   UE5.%VER:~1% Package
echo ============================================
echo   Editor : %UE_DIR%
echo   Project: %PROJ%
echo   Output : %ARCHIVE%
echo   Target : 
if %DO_WIN64%==1 echo            - Win64
if %DO_LINUX%==1 echo            - Linux
echo ============================================
echo.

set /a TOTAL=0
if %DO_WIN64%==1 set /a TOTAL+=1
if %DO_LINUX%==1 set /a TOTAL+=1

set /a STEP=0

if %DO_WIN64%==0 goto :skip_win

set /a STEP+=1
echo [%STEP%/%TOTAL%] Packaging Win64 ...
echo.

call "%UAT%" BuildCookRun ^
    -project="%PROJ%" ^
    -platform=Win64 ^
    -clientconfig=Development ^
    -build -cook -stage -pak -archive ^
    -archivedirectory="%ARCHIVE%" ^
    -utf8output

if %errorlevel% neq 0 (
    echo.
    echo [FAIL] Win64 package failed!
    pause
    exit /b 1
)

:: Rename Windows -> WindowsXX
if exist "%ARCHIVE%\Windows%VER%" rd /s /q "%ARCHIVE%\Windows%VER%"
ren "%ARCHIVE%\Windows" "Windows%VER%"

echo.
echo [OK] Win64 done.
echo.

:skip_win

if %DO_LINUX%==0 goto :done

set /a STEP+=1
echo [%STEP%/%TOTAL%] Packaging Linux ...
echo.

if not exist "%LINUX_TOOLCHAIN%" (
    echo [ERROR] Toolchain not found: %LINUX_TOOLCHAIN%
    pause
    exit /b 1
)

set "LINUX_MULTIARCH_ROOT=%LINUX_TOOLCHAIN%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "[System.Environment]::SetEnvironmentVariable('LINUX_MULTIARCH_ROOT', '%LINUX_TOOLCHAIN%', 'User')" >nul
echo   Toolchain: %TOOLCHAIN%
echo.

call "%UAT%" BuildCookRun ^
    -project="%PROJ%" ^
    -platform=Linux ^
    -clientconfig=Development ^
    -build -cook -stage -pak -archive ^
    -archivedirectory="%ARCHIVE%" ^
    -utf8output

if %errorlevel% neq 0 (
    echo.
    echo [FAIL] Linux package failed!
    pause
    exit /b 1
)

:: Rename Linux -> LinuxXX
if exist "%ARCHIVE%\Linux%VER%" rd /s /q "%ARCHIVE%\Linux%VER%"
ren "%ARCHIVE%\Linux" "Linux%VER%"

echo.
echo [OK] Linux done.

:done
echo.
echo ============================================
echo   Done: UE5.%VER:~1%
if %DO_WIN64%==1 echo   Win64: %ARCHIVE%\Windows%VER%
if %DO_LINUX%==1 echo   Linux: %ARCHIVE%\Linux%VER%
echo ============================================
echo.

if %DO_WIN64%==1 start "" "%ARCHIVE%\Windows%VER%"
if %DO_WIN64%==0 if %DO_LINUX%==1 start "" "%ARCHIVE%\Linux%VER%"
pause
