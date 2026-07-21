@echo off
REM ============================================================
REM Build WebNativeBrowserHelper.exe — CEF subprocess for Win64
REM Uses Visual Studio 2022 + CEF SDK from the plugin's ThirdParty directory.
REM
REM Usage: double-click or run from command prompt.
REM Output: Plugins/WebNativeBrowser/Binaries/ThirdParty/CEF/Win64/WebNativeBrowserHelper.exe
REM ============================================================

call "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat" x64 >nul 2>&1
if %ERRORLEVEL% neq 0 (
    echo [FAIL] Visual Studio 2022 Professional not found.
    exit /b %ERRORLEVEL%
)

set PLUGIN=e:\GitProjects\SmartFactory\UE51_Webview\Plugins\WebNativeBrowser
set SRC=%PLUGIN%\Source\WebNativeBrowserHelper\Private\WebNativeBrowserHelper.cpp
set CEF=%PLUGIN%\Source\ThirdParty\CEF\Win64
set OUT=%PLUGIN%\Binaries\ThirdParty\CEF\Win64
set BIN=%PLUGIN%\Intermediate\Helper

if not exist "%BIN%" mkdir "%BIN%"
if not exist "%OUT%" mkdir "%OUT%"

echo.
echo ==========================================
echo Building WebNativeBrowserHelper.exe (Win64)...
echo ==========================================
echo Source:  %SRC%
echo CEF SDK: %CEF%
echo Output:  %OUT%\WebNativeBrowserHelper.exe
echo.

cl /nologo /std:c++17 /O2 /MD /EHsc /D_WINDOWS /DNDEBUG /DNOMINMAX /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /I"%CEF%" /I"%CEF%\include" /Fo"%BIN%/" /Fe"%OUT%\WebNativeBrowserHelper.exe" "%SRC%" /link /SUBSYSTEM:WINDOWS /MACHINE:x64 "%CEF%\lib\libcef.lib" "%CEF%\lib\libcef_dll_wrapper.lib" kernel32.lib user32.lib gdi32.lib advapi32.lib shell32.lib ole32.lib oleaut32.lib comdlg32.lib ws2_32.lib dbghelp.lib

if %ERRORLEVEL% equ 0 (
    echo.
    echo [OK] WebNativeBrowserHelper.exe built successfully.
    echo      Location: %OUT%\WebNativeBrowserHelper.exe
) else (
    echo.
    echo [FAIL] Build failed with error %ERRORLEVEL%.
)

exit /b %ERRORLEVEL%
