@echo off
REM ============================================================
REM  TreadVR — HidHide driver installer
REM  ============================================================
REM  HidHide is a kernel-mode HID filter driver that can hide
REM  specific HID devices from applications. We use it to hide
REM  tread mice from games (so games don't see them via RawInput)
REM  while still letting TreadVR.exe read them.
REM
REM  HidHide is actively maintained by Nefarius (unlike ViGEmBus
REM  which is archived). Source: https://github.com/nefarius/HidHide
REM
REM  This script:
REM    1. Checks if HidHide is already installed
REM    2. Downloads the latest MSI installer
REM    3. Runs it (prompts for elevation)
REM    4. Prompts for reboot (kernel driver needs reboot to load)
REM
REM  Run from any command prompt. No admin required to start.
REM ============================================================
setlocal enabledelayedexpansion

echo ============================================================
echo  TreadVR HidHide Driver Installer
echo ============================================================
echo.

REM ---- Check if already installed ----
sc query "HidHide" >nul 2>nul
if not errorlevel 1 (
    echo [info] HidHide service already detected on this system.
    echo [info] If you want to reinstall, uninstall it first from:
    echo [info]   Settings ^> Apps ^> Installed apps ^> HidHide
    echo.
    goto verify_driver
)

REM ---- Download ----
REM HidHide release assets are version-specific (e.g., HidHide_1.5.230_x64.exe).
REM We use the GitHub API to find the latest release URL automatically.
set "API_URL=https://api.github.com/repos/nefarius/HidHide/releases/latest"
set "DOWNLOAD_DIR=%TEMP%\TreadVR_Install"
set "INSTALLER=%DOWNLOAD_DIR%\HidHide_Installer.exe"

echo [1/3] Downloading HidHide installer...
echo       Querying GitHub for latest release...
echo.
if not exist "%DOWNLOAD_DIR%" mkdir "%DOWNLOAD_DIR%"

REM Use PowerShell to query GitHub API and download the .exe asset
powershell -NoProfile -Command ^
    "$ProgressPreference = 'SilentlyContinue';" ^
    "[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12;" ^
    "$release = Invoke-RestMethod -Uri '%API_URL%' -Headers @{'User-Agent'='TreadVR'};" ^
    "$asset = $release.assets | Where-Object { $_.name -like '*x64.exe' } | Select-Object -First 1;" ^
    "if (-not $asset) { Write-Error 'No x64 .exe asset found in latest HidHide release'; exit 1 };" ^
    "Write-Host ('Downloading: ' + $asset.browser_download_url);" ^
    "Invoke-WebRequest -Uri $asset.browser_download_url -OutFile '%INSTALLER%' -UseBasicParsing"

if not exist "%INSTALLER%" (
    echo [error] Download failed.
    echo [error] Try manually downloading from:
    echo [error]   https://github.com/nefarius/HidHide/releases/latest
    echo [error] Look for the x64 .exe file and save as:
    echo [error]   %INSTALLER%
    exit /b 1
)

echo.
echo [2/3] Launching installer. Click through the prompts.
echo       (The installer will request admin permission.)
echo       IMPORTANT: When prompted, choose "Install" (not "Repair" or "Remove").
echo.

"%INSTALLER%"

REM ---- Verify install ----
:verify_driver
echo.
echo [3/3] Verifying installation...
sc query "HidHide" >nul 2>nul
if errorlevel 1 (
    echo [warning] HidHide service not detected after install.
    echo [warning] Possible causes:
    echo [warning]   - Install was cancelled
    echo [warning]   - Reboot required (kernel driver loads after reboot)
    echo [warning]   - Antivirus blocked the driver
    echo [warning].
    echo [warning] Try running this script again after rebooting.
    goto cleanup
)

echo [success] HidHide driver installed successfully.
echo.
echo ============================================================
echo  REBOOT REQUIRED
echo.
echo  HidHide is a kernel-mode driver — Windows must reboot to
echo  load it. After reboot, run:
echo.
echo    build\configure_hidhide.exe status
echo.
echo  to verify the driver is running, then see
echo  docs\HIDHIDE_SETUP.md for next steps.
echo ============================================================
echo.
pause

:cleanup
endlocal
