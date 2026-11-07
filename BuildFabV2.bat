@echo off
setlocal EnableExtensions
chcp 65001 >nul
title WebNativeBrowser Fab V2 Package Builder (Closed Static-Library)

:: HARDENING (two gates, so a failed compile can no longer print [SUCCESS]):
::   1) doc\buildfab\Build-FabV2Packages.ps1 now checks the UnrealBuildTool exit
::      code and aborts with [FAIL] on a non-zero result instead of packing the
::      previous build's stale objects; the exit code propagates back here.
::   2) after linking, every WebNativeCoreUe*.lib/.a must contain the UTF-16
::      marker [WNB][ALPHA] (override: WNB_BUILD_SENTINEL, skip: WNB_SKIP_BUILD_SENTINEL=1).
:: ============================================================
::  BuildFabV2.bat - Fab V2 source-compliant package builder
::  (closed static-library mode: Win64 .lib / Linux .a, no UE
::   precompiled DLLs, no Binaries/Intermediate in the package).
::
::  Usage:
::    BuildFabV2.bat [Version] [Platform] [-ToTest] [-BuildLinuxEditorLib]
::
::    Version  : UE51-UE58 | 51-58 | 5.1-5.8 | All   (default All)
::    Platform : All | Win64 | Linux | LinuxArm64     (default All)
::    -ToTest  : also sync the built plugin to the UE_WebNative
::               test project (plugins dir)
::    -BuildLinuxEditorLib : also rebuild the Linux Editor UE-layer library
::               (libWebNativeCoreUeEditor.a). This temporarily patches
::               Engine\Config\BaseEngine.ini (auto-restored + SHA256
::               verified); OFF by default to keep the engine untouched.
::
::  NOTE: closed libraries are ALWAYS rebuilt before packaging:
::  - WebNativeEngine.lib / .a from src/ (Windows cl / Linux clang)
::  - WebNativeCoreUe.lib / WebNativeCoreUeGame.lib (UE layer, -NoPCH)
::  so a modified source always ends up in the release package.
::
::  Examples:
::    BuildFabV2.bat UE51 All     -> rebuild libs + package UE5.1 all platforms
::    BuildFabV2.bat UE51 Win64   -> rebuild libs + package UE5.1 Win64 only
::    BuildFabV2.bat All All      -> every version with closed libs
::    BuildFabV2.bat UE51 All -ToTest
::
::  Output: e:\WebNativeBrowser\FabV2Release\
:: ============================================================

set "VER=%~1"
set "PLAT=%~2"

set "TOTEST_SWITCH="
for %%O in ("%~3") do (
    if /i "%%~O"=="-ToTest" set "TOTEST_SWITCH=-ToTest"
)

set "BUILDEDITOR_SWITCH="
for %%O in ("%~3") do (
    if /i "%%~O"=="-BuildLinuxEditorLib" set "BUILDEDITOR_SWITCH=-BuildLinuxEditorLib"
)

if not defined VER set "VER=All"
if not defined PLAT set "PLAT=All"

echo %VER%| findstr /r /i "^all$ ^5[1-8]$ ^ue5[1-8]$ ^5\.[1-8]$" >nul
if errorlevel 1 (
    echo [ERROR] Invalid UE version: %VER%
    echo   Valid: UE51-UE58, 51-58, 5.1-5.8, or All
    exit /b 1
)

echo %PLAT%| findstr /r /i "^all$ ^win64$ ^windows$ ^linux$ ^linuxarm64$ ^arm64$" >nul
if errorlevel 1 (
    echo [ERROR] Invalid platform: %PLAT%
    echo   Valid: All, Win64, Linux, LinuxArm64
    exit /b 1
)

if not defined TOTEST_SWITCH set "TOTEST_SWITCH="

echo ============================================================
echo   WebNativeBrowser Fab V2 - Closed Library Package
echo ============================================================
echo   Version : %VER%
echo   Platform: %PLAT%
if defined TOTEST_SWITCH echo   ToTest  : sync to UE_WebNative
echo   Libraries: rebuilt from src before packaging
echo ============================================================
echo.

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass ^
    -File "%~dp0doc\buildfab\Build-FabV2Packages.ps1" ^
    -Version "%VER%" ^
    -Platform "%PLAT%" ^
    -Force ^
    %TOTEST_SWITCH% ^
    %BUILDEDITOR_SWITCH%

set "RESULT=%ERRORLEVEL%"
echo.
if "%RESULT%"=="0" (
    echo [SUCCESS] Fab V2 packages generated under e:\WebNativeBrowser\FabV2Release
) else (
    echo [FAIL] Builder returned errors - exit code %RESULT%. Check the log above.
)
exit /b %RESULT%
