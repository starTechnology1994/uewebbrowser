@echo off
chcp 65001 >nul
title WebNativeBrowser License Server
echo ========================================
echo  WebNativeBrowser License Server
echo ========================================
echo.

REM Check Python
where python >nul 2>&1
if %ERRORLEVEL% neq 0 (
    echo [ERROR] Python not found. Please install Python 3.8+
    pause
    exit /b 1
)

REM Create virtual environment
if not exist "venv" (
    echo [1/3] Creating virtual environment...
    python -m venv venv
)

REM Install dependencies
echo [2/3] Installing dependencies...
call venv\Scripts\activate.bat
pip install -r requirements.txt -q

REM Start server in a separate window so the launcher can proceed
echo [3/3] Starting server in a new window ...
start "WNB License Server" cmd /k "call venv\Scripts\activate.bat && python app.py"

REM Wait for Flask to bind port 5000 (poll up to ~10s)
echo Waiting for server to be ready ...
set /a READY=0
for /L %%i in (1,1,20) do (
    timeout /t 1 /nobreak >nul
    netstat -ano | findstr /R "[:]5000 " >nul 2>&1
    if not errorlevel 1 (
        set /a READY=1
        goto :OPEN_BROWSER
    )
)

:OPEN_BROWSER
if %READY%==1 (
    echo Server is up. Opening browser ...
) else (
    echo [WARN] Server didn't bind 5000 within 20s; opening browser anyway ...
    echo        Check the server window for startup errors.
)
start "" "http://localhost:5000"

echo.
echo ========================================
echo  Browser opened at http://localhost:5000
echo  Close the "WNB License Server" window to stop the service.
echo  You can close this window safely; the server keeps running.
echo ========================================
echo.
