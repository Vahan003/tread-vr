@echo off
REM ============================================================
REM  TreadVR - All-in-one setup and build script
REM  ============================================================
REM  This script does everything:
REM    1. Installs ViGEmBus driver (required)
REM    2. Installs Interception driver (optional, for game isolation)
REM    3. Installs HidHide driver (optional, for device hiding)
REM    4. Builds TreadVR.exe + configure_hidhide.exe
REM
REM  Run from "x64 Native Tools Command Prompt for VS 2022"
REM  (needed for step 4 - the build step).
REM ============================================================

echo ============================================================
echo  TreadVR All-in-One Setup
echo ============================================================
echo.

REM Save the script's directory
set "TREADVR_DIR=%~dp0"
if "%TREADVR_DIR:~-1%"=="\" set "TREADVR_DIR=%TREADVR_DIR:~0,-1%"

REM ---- Step 1: ViGEmBus ----
echo [1/4] ViGEmBus driver...
sc query "NefariusViGEmBus" >nul 2>nul
if not errorlevel 1 (
    echo       Already installed. Skipping.
) else (
    echo       Not found. Running installer...
    call "%TREADVR_DIR%\install_vigem.bat"
)
echo.

REM ---- Step 2: Interception ----
echo [2/4] Interception driver...
if exist "%TREADVR_DIR%\build\interception.dll" (
    echo       interception.dll found. Skipping.
) else (
    echo       Not found. Running installer...
    call "%TREADVR_DIR%\install_interception.bat"
)
echo.

REM ---- Step 3: HidHide ----
echo [3/4] HidHide driver (optional)...
sc query "HidHide" >nul 2>nul
if not errorlevel 1 (
    echo       Already installed. Skipping.
) else (
    echo       Not found. Running installer...
    call "%TREADVR_DIR%\install_hidhide.bat"
)
echo.

REM ---- Step 4: Build ----
echo [4/4] Building TreadVR...

where cl.exe >nul 2>nul
if errorlevel 1 goto :no_compiler

REM Run build.bat from the TreadVR directory
pushd "%TREADVR_DIR%"
call build.bat
popd

if exist "%TREADVR_DIR%\build\TreadVR.exe" goto :build_ok

echo [error] Build failed - TreadVR.exe not found.
echo [error] Try building separately: cd to TreadVR dir and run build.bat
pause
exit /b 1

:build_ok
echo.
echo ============================================================
echo  Setup complete!
echo.
echo  If any drivers were installed, REBOOT now.
echo.
echo  After reboot:
echo    build\TreadVR.exe --list                         List mice
echo    build\TreadVR.exe --reels --left 0 --right 1     Start daemon
echo    build\TreadVR.exe --reels --left 0 --right 1 --interception
echo                                               With game isolation (admin)
echo ============================================================
echo.
pause
exit /b 0

:no_compiler
echo [error] cl.exe not found. Build skipped.
echo [error] Run from "x64 Native Tools Command Prompt for VS 2022".
echo [error] Or build separately: build.bat
pause
exit /b 1
