@echo off
setlocal EnableExtensions
chcp 65001 >nul
title WebNativeBrowser Fab Package Builder

set "SELECTED_VERSION=%~1"
set "SELECTED_PLATFORM=%~2"
set "INTERACTIVE=0"

if not defined SELECTED_VERSION (
	set "INTERACTIVE=1"
	echo.
	echo ============================================================
	echo   WebNativeBrowser Fab Closed Package Builder
	echo ============================================================
	echo.
	echo   Version: 5.1 - 5.8
	echo   ENTER:   build every installed engine version
	echo.
	set /p "SELECTED_VERSION=Select UE version [default All]: "
)

if not defined SELECTED_VERSION set "SELECTED_VERSION=All"

if "%INTERACTIVE%"=="1" (
	echo.
	echo   Platform: Win64 / Linux / LinuxArm64 / All
	echo   ENTER:    build the Fab-ready Win64 + Linux + LinuxArm64 package
	echo.
	set /p "SELECTED_PLATFORM=Select target platform [default All]: "
)

if not defined SELECTED_PLATFORM set "SELECTED_PLATFORM=All"

echo.
echo   Version : %SELECTED_VERSION%
echo   Platform: %SELECTED_PLATFORM%
echo   Engines : C:\Program Files\Epic Games\UE_5.x
echo.

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass ^
	-File "%~dp0doc\buildfab\Build-FabPackages.ps1" ^
	-Version "%SELECTED_VERSION%" ^
	-Platform "%SELECTED_PLATFORM%" ^
	-Force

set "BUILD_EXIT_CODE=%ERRORLEVEL%"

echo.
if "%BUILD_EXIT_CODE%"=="0" (
	echo [SUCCESS] Fab closed packages were generated.
) else (
	echo [FAILED] Builder returned exit code %BUILD_EXIT_CODE%.
)

if "%INTERACTIVE%"=="1" pause
exit /b %BUILD_EXIT_CODE%
