@echo off
REM ============================================================
REM  Build script for configure_hidhide.exe
REM  Run from "x64 Native Tools Command Prompt for VS 2022".
REM ============================================================
setlocal

where cl.exe >nul 2>nul
if errorlevel 1 (
    echo [error] cl.exe not found. Run from
    echo [error] "x64 Native Tools Command Prompt for VS 2022".
    exit /b 1
)

if not exist build mkdir build 2>nul

echo [info] Compiling configure_hidhide.exe...
cl.exe /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /nologo /EHsc ^
    /Fe:build\configure_hidhide.exe ^
    tools\configure_hidhide.c ^
    /link /SUBSYSTEM:CONSOLE /NOLOGO

if errorlevel 1 (
    echo [error] Build failed.
    exit /b 1
)

echo.
echo [success] Built: build\configure_hidhide.exe
echo.
echo Next steps:
echo   1. Install HidHide driver: install_hidhide.bat
echo   2. Get device instance IDs: TreadVR.exe --list
echo   3. Hide a tread mouse:    build\configure_hidhide.exe hide "HID\VID_xxxx^&PID_xxxx\..."
echo   4. Whitelist TreadVR:     build\configure_hidhide.exe whitelist "C:\path\to\TreadVR.exe"
echo   5. Verify:                build\configure_hidhide.exe list
echo.

endlocal
