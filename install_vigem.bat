@echo off
REM ============================================================
REM  TreadVR — ViGEmBus installer + security hardening
REM  ============================================================
REM  ViGEmBus was archived in December 2023. The last release
REM  (v1.22.0, Nov 2023) REMOVED the updater component entirely,
REM  which eliminates the IP-leak security risk from older
REM  versions.
REM
REM  This script:
REM    1. Downloads ViGEmBus v1.22.0 (last, archived release)
REM    2. Installs it (prompts for elevation)
REM    3. Detects any leftover updater service from older installs
REM       and disables it as defense-in-depth
REM    4. Points you to Legacinator if you have an old version
REM       that needs the updater patched (rare for fresh installs)
REM
REM  Run from any command prompt. No admin required to start;
REM  the script will request elevation when needed.
REM ============================================================
setlocal enabledelayedexpansion

set "VERSION=1.22.0"
set "URL=https://github.com/nefarius/ViGEmBus/releases/download/v1.22.0/ViGEmBus_1.22.0_x64_x86_arm64.exe"
set "DOWNLOAD_DIR=%TEMP%\TreadVR_Install"
set "INSTALLER=%DOWNLOAD_DIR%\ViGEmBus_Setup_%VERSION%.exe"

echo ============================================================
echo  TreadVR ViGEmBus Installer
echo  Version: %VERSION% (last archived release, no updater)
echo ============================================================
echo.

REM ---- Check if already installed ----
sc query "NefariusViGEmBus" >nul 2>nul
if not errorlevel 1 (
    echo [info] ViGEmBus service already detected on this system.
    echo [info] Skipping install. If you want to reinstall, uninstall
    echo [info] it first from: Settings ^> Apps ^> Installed apps ^> ViGEmBus
    echo.
    goto check_updater
)

REM ---- Download ----
echo [1/3] Downloading ViGEmBus v%VERSION%...
echo       URL: %URL%
echo.
if not exist "%DOWNLOAD_DIR%" mkdir "%DOWNLOAD_DIR%"

REM Try curl (Windows 10+ ships with it)
where curl >nul 2>nul
if not errorlevel 1 (
    curl -L -o "%INSTALLER%" "%URL%"
) else (
    REM Fallback to PowerShell
    powershell -NoProfile -Command ^
        "[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12; ^
         $ProgressPreference = 'SilentlyContinue'; ^
         Invoke-WebRequest -Uri '%URL%' -OutFile '%INSTALLER%' -UseBasicParsing"
)

if not exist "%INSTALLER%" (
    echo [error] Download failed.
    echo [error] Try manually downloading from:
    echo [error]   https://github.com/nefarius/ViGEmBus/releases/tag/v%VERSION%
    echo [error] Save as: %INSTALLER%
    exit /b 1
)

echo.
echo [2/3] Launching installer. Click through the prompts.
echo       (The installer will request admin permission.)
echo.
"%INSTALLER%"

REM ---- Verify install ----
echo.
echo [3/3] Verifying installation...
sc query "NefariusViGEmBus" >nul 2>nul
if errorlevel 1 (
    echo [warning] ViGEmBus service not detected after install.
    echo [warning] Possible causes:
    echo [warning]   - Install was cancelled
    echo [warning]   - Reboot required (Windows sometimes defers driver install)
    echo [warning]   - Antivirus blocked the driver
    echo [warning].
    echo [warning] Try running this script again after rebooting.
    goto cleanup
)

echo [success] ViGEmBus driver installed successfully.
echo.

REM ---- Check for leftover updater service (from older versions) ----
:check_updater

sc query "NefariusViGEmUpdater" >nul 2>nul
if errorlevel 1 (
    echo [info] No leftover updater service detected. v1.22.0 ships without one.
    echo [info] Your installation is secure.
    goto cleanup
)

echo.
echo [warning] Old ViGEmBus updater service detected!
echo [warning] This is the service that contacts retired domains and
echo [warning] could leak your public IP address.
echo.
echo [fix] Disabling the updater service now (defense-in-depth)...
echo.

REM Need elevation to modify services
net session >nul 2>nul
if errorlevel 1 (
    echo [info] Requesting admin permission to disable updater service...
    powershell -Command "Start-Process -FilePath '%~f0' -Verb RunAs -ArgumentList 'disable_updater'"
    exit /b 0
)

:disable_updater
sc stop "NefariusViGEmUpdater" >nul 2>nul
sc config "NefariusViGEmUpdater" start= disabled >nul 2>nul
if errorlevel 1 (
    echo [warning] Could not disable the updater service automatically.
    echo [warning] Please run Legacinator to fix this:
    echo [warning]   https://github.com/nefarius/Legacinator/releases
    echo [warning] Download the latest .zip, extract, run Legacinator.exe as admin.
) else (
    echo [success] Updater service disabled.
    echo [info] For full cleanup of legacy updater artifacts, you may also run
    echo [info] Legacinator: https://github.com/nefarius/Legacinator/releases
)

:cleanup
echo.
echo ============================================================
echo  Done.
echo.
echo  Next steps:
echo    1. Reboot (recommended after driver installs)
echo    2. Verify in Device Manager ^> System devices ^> ViGEmBus Driver
echo    3. Run TreadVR:  build\TreadVR.exe
echo ============================================================
echo.
pause
endlocal
