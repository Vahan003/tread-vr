@echo off
REM ============================================================
REM  TreadVR — Interception driver installer + SDK setup
REM  ============================================================
REM  Interception is a kernel-mode filter driver that intercepts
REM  mouse/keyboard input BELOW mouclass.sys.
REM
REM  Source: https://github.com/oblitum/Interception
REM ============================================================
setlocal enabledelayedexpansion

echo ============================================================
echo  TreadVR Interception Driver Installer
echo ============================================================
echo.

set "DOWNLOAD_DIR=%TEMP%\TreadVR_Interception"
set "ZIPFILE=%DOWNLOAD_DIR%\Interception.zip"

REM ---- Check if already set up (DLL exists) ----
if exist "%~dp0build\interception.dll" (
    echo [info] interception.dll already found in build\.
    echo [info] If driver needs reinstall, run:
    echo [info]   install-interception.exe /uninstall
    echo [info]   install-interception.exe /install
    echo.
    goto :eof
)

REM ---- Create download directory ----
if not exist "%DOWNLOAD_DIR%" mkdir "%DOWNLOAD_DIR%"

REM ---- Download ----
echo [1/4] Downloading Interception...
echo.

where curl >nul 2>nul
if not errorlevel 1 (
    curl -L -o "%ZIPFILE%" "https://github.com/oblitum/Interception/releases/download/v1.0.1/Interception.zip"
) else (
    powershell -NoProfile -Command "[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12; $ProgressPreference = 'SilentlyContinue'; Invoke-WebRequest -Uri 'https://github.com/oblitum/Interception/releases/download/v1.0.1/Interception.zip' -OutFile '%ZIPFILE%' -UseBasicParsing"
)

if not exist "%ZIPFILE%" (
    echo [error] Download failed.
    goto :eof
)

echo.
echo [info] Download complete.
echo.

REM ---- Extract ----
echo [2/4] Extracting...
powershell -NoProfile -Command "Expand-Archive -Path '%ZIPFILE%' -DestinationPath '%DOWNLOAD_DIR%' -Force"

REM Find install-interception.exe in "command line installer" folder
set "INSTALLER="
for /r "%DOWNLOAD_DIR%" %%f in (install-interception.exe) do (
    set "testpath=%%f"
    if "!testpath:\command line installer\=!" NEQ "!testpath!" (
        set "INSTALLER=%%f"
    )
)

REM Fallback: if not found in "command line installer", try any
if not defined INSTALLER (
    for /r "%DOWNLOAD_DIR%" %%f in (install-interception.exe) do (
        set "INSTALLER=%%f"
    )
)

if not defined INSTALLER (
    echo [error] install-interception.exe not found.
    goto :eof
)

echo [info] Found: %INSTALLER%
echo.

REM ---- Install driver ----
echo [3/4] Installing Interception driver...
echo.
echo    NOTE: A new console window will open for the installer.
echo    It needs Administrator privileges. Click Yes on the UAC prompt.
echo    The installer window will stay open so you can see the result.
echo.

REM Write a helper batch file that runs the installer and pauses
set "HELPER=%DOWNLOAD_DIR%\run_install.bat"
echo @echo off > "%HELPER%"
echo echo Installing Interception driver... >> "%HELPER%"
echo call "%INSTALLER%" /install >> "%HELPER%"
echo echo. >> "%HELPER%"
echo echo Installation complete. >> "%HELPER%"
echo echo. >> "%HELPER%"
echo pause >> "%HELPER%"

REM Elevate using VBScript (more reliable than PowerShell Start-Process)
set "VBS=%DOWNLOAD_DIR%\elevate.vbs"
echo Set UAC = CreateObject("Shell.Application") > "%VBS%"
echo UAC.ShellExecute "%HELPER%", "", "", "runas", 1 >> "%VBS%"
cscript //nologo "%VBS%"

echo.
echo [info] Driver installation window has closed.
echo.

REM ---- Copy SDK files ----
echo [4/4] Copying SDK files...

set "HDR_DIR="
for /r "%DOWNLOAD_DIR%" %%f in (interception.h) do (
    set "HDR_DIR=%%~dpf"
    set "HDR_DIR=!HDR_DIR:~0,-1!"
)

set "DLL_PATH="
for /r "%DOWNLOAD_DIR%" %%f in (interception.dll) do (
    set "dllcheck=%%f"
    if "!dllcheck:\x64\=!" NEQ "!dllcheck!" (
        set "DLL_PATH=%%f"
    )
)
if not defined DLL_PATH (
    for /r "%DOWNLOAD_DIR%" %%f in (interception.dll) do (
        if %%~zf GTR 0 set "DLL_PATH=%%f"
    )
)

set "LIB_PATH="
for /r "%DOWNLOAD_DIR%" %%f in (interception.lib) do (
    set "libcheck=%%f"
    if "!libcheck:\x64\=!" NEQ "!libcheck!" (
        set "LIB_PATH=%%f"
    )
)
if not defined LIB_PATH (
    for /r "%DOWNLOAD_DIR%" %%f in (interception.lib) do (
        if %%~zf GTR 0 set "LIB_PATH=%%f"
    )
)

if not exist "%~dp0deps\interception\include" mkdir "%~dp0deps\interception\include"
if not exist "%~dp0deps\interception\lib\x64" mkdir "%~dp0deps\interception\lib\x64"
if not exist "%~dp0build" mkdir "%~dp0build"

if defined HDR_DIR (
    copy /Y "!HDR_DIR!\interception.h" "%~dp0deps\interception\include\" >nul 2>nul
    echo [info] Header:  deps\interception\include\interception.h
)
if defined DLL_PATH (
    copy /Y "!DLL_PATH!" "%~dp0build\interception.dll" >nul 2>nul
    copy /Y "!DLL_PATH!" "%~dp0interception.dll" >nul 2>nul
    echo [info] DLL:     build\interception.dll
)
if defined LIB_PATH (
    copy /Y "!LIB_PATH!" "%~dp0deps\interception\lib\x64\interception.lib" >nul 2>nul
    echo [info] Lib:     deps\interception\lib\x64\interception.lib
)

echo.
echo ============================================================
echo  REBOOT REQUIRED
echo.
echo  After reboot, run TreadVR as Administrator and press 'I'
echo  to switch to Interception mode.
echo ============================================================
echo.
pause
endlocal
