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

:: ============================================================
:: Multi-PC engine directory compatibility
::   Office PC: C:\Program Files\Epic Games (5.1/5.2/5.3/5.8)
::              D:\Program Files\Epic Games (5.4/5.5/5.6/5.7)
::   Home PC  : E:\Program Files\Epic Games (5.1-5.8)
:: Probe each existing engine root and invoke the builder;
:: the ps1 script skips engine versions not installed there.
:: Add a new line below for extra PC paths:
::   call :CollectRoot "X:\..."
:: ============================================================

set "MINOR="
if /i not "%SELECTED_VERSION%"=="All" (
	echo %SELECTED_VERSION%| findstr /r /i "^5\.[1-8]$" >nul
	if errorlevel 1 (
		echo %SELECTED_VERSION%| findstr /r /i "^5[1-8]$" >nul
	)
	if errorlevel 1 (
		echo.
		echo [ERROR] Invalid UE version: %SELECTED_VERSION%
		echo Valid: 5.1 - 5.8, or All
		exit /b 1
	)
	if "%SELECTED_VERSION:~1,1%"=="." (
		set "MINOR=%SELECTED_VERSION:~2,1%"
	) else (
		set "MINOR=%SELECTED_VERSION:~1,1%"
	)
)

set "ENGINE_ROOTS="
call :CollectRoot "C:\Program Files\Epic Games"
call :CollectRoot "D:\Program Files\Epic Games"
call :CollectRoot "E:\Program Files\Epic Games"

if not defined ENGINE_ROOTS (
	echo.
	echo [ERROR] No UE engine directory found.
	if defined MINOR (
		echo   Need: UE_5.%MINOR% under any of the engine roots
	) else (
		echo   Need: UE_5.x under any of the engine roots
	)
	echo   Checked: C:\Program Files\Epic Games / D:\Program Files\Epic Games / E:\Program Files\Epic Games
	exit /b 1
)

echo.
echo   Version : %SELECTED_VERSION%
echo   Platform: %SELECTED_PLATFORM%
echo   Engines :%ENGINE_ROOTS%
echo.

set "BUILD_EXIT_CODE=0"
for %%R in (%ENGINE_ROOTS%) do (
	echo.
	echo ============================================================
	echo   Engine root : %%~R
	echo ============================================================
	powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass ^
		-File "%~dp0doc\buildfab\Build-FabPackages.ps1" ^
		-Version "%SELECTED_VERSION%" ^
		-Platform "%SELECTED_PLATFORM%" ^
		-EngineBaseDirectory "%%~R" ^
		-Force
	if errorlevel 1 set "BUILD_EXIT_CODE=1"
)

echo.
if "%BUILD_EXIT_CODE%"=="0" (
	echo [SUCCESS] Fab closed packages were generated.
) else (
	echo [FAILED] Builder returned errors. Check the log above.
)

if "%INTERACTIVE%"=="1" pause
exit /b %BUILD_EXIT_CODE%

:CollectRoot
if not exist "%~1" exit /b 0
if defined MINOR (
	if exist "%~1\UE_5.%MINOR%" (
		set "ENGINE_ROOTS=%ENGINE_ROOTS% "%~1""
	)
	exit /b 0
)
for /d %%D in ("%~1\UE_5.*") do (
	set "ENGINE_ROOTS=%ENGINE_ROOTS% "%~1""
	exit /b 0
)
exit /b 0
