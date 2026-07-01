@echo off
REM ============================================================
REM  TreadVR build script (no CMake required)
REM  Uses cl.exe directly. Run from "x64 Native Tools Command
REM  Prompt for VS 2022" (or VS 2019).
REM ============================================================
setlocal enabledelayedexpansion

REM ---- Locate ViGEmClient SDK ----
set "VIGEM_SDK="

echo [info] Checking VIGEM_CLIENT_SDK env var...
echo [info]   CMD sees: "%VIGEM_CLIENT_SDK%"
echo.

REM Try each candidate path. The "%%~P" strips surrounding quotes
REM so we can re-quote safely inside the if-exist check.
for %%P in (
    "%VIGEM_CLIENT_SDK%"
    "C:\Program Files\ViGEm Client\SDK"
    "C:\Program Files (x86)\ViGEm Client\SDK"
    "C:\ViGEm"
    "%~dp0deps\ViGEmClient"
) do (
    if not "%%~P"=="" (
        if exist "%%~P\include\ViGEm\ViGEmClient.h" (
            set "VIGEM_SDK=%%~P"
            goto found_vigem
        )
    )
)

echo [error] ViGEmClient SDK not found.
echo [error].
echo [error] Checked these paths (none had include\ViGEm\ViGEmClient.h):
echo [error]   1. %%VIGEM_CLIENT_SDK%% = "%VIGEM_CLIENT_SDK%"
echo [error]   2. C:\Program Files\ViGEm Client\SDK
echo [error]   3. C:\Program Files (x86)\ViGEm Client\SDK
echo [error]   4. C:\ViGEm
echo [error]   5. %~dp0deps\ViGEmClient
echo [error].
echo [error] The SDK needs this exact layout:
echo [error]   ^<root^>\include\ViGEm\ViGEmClient.h
echo [error]   ^<root^>\lib\x64\ViGEmClient.lib
echo [error].
echo [error] If you built ViGEmClient from source (Option A):
echo [error]   1. Copy include\ViGEm\* to ^<root^>\include\ViGEm\
echo [error]   2. Copy bin\Release\x64\ViGEmClient.lib to ^<root^>\lib\x64\
echo [error]   3. Set VIGEM_CLIENT_SDK env var: setx VIGEM_CLIENT_SDK "^<root^>"
echo [error]   4. CLOSE AND REOPEN your terminal (setx only affects new sessions)
echo [error]   5. Verify in CMD: echo %%VIGEM_CLIENT_SDK%%
exit /b 1

:found_vigem
echo [info] ViGEm SDK found: %VIGEM_SDK%
echo [info]   Header: "%VIGEM_SDK%\include\ViGEm\ViGEmClient.h"
echo [info]   Lib:    "%VIGEM_SDK%\lib\x64\ViGEmClient.lib"

REM Verify both header and lib actually exist
if not exist "%VIGEM_SDK%\include\ViGEm\ViGEmClient.h" (
    echo [error] Header not found at expected path. See above.
    exit /b 1
)
if not exist "%VIGEM_SDK%\lib\x64\ViGEmClient.lib" (
    echo [error] ViGEmClient.lib not found at:
    echo [error]   "%VIGEM_SDK%\lib\x64\ViGEmClient.lib"
    echo [error] Did you copy the .lib file to lib\x64\?
    exit /b 1
)
echo [info] Both header and lib verified.
echo.

REM ---- Verify cl.exe is on PATH ----
where cl.exe >nul 2>nul
if errorlevel 1 (
    echo [error] cl.exe not found. Run this script from
    echo [error] "x64 Native Tools Command Prompt for VS 2022".
    exit /b 1
)

REM ---- Build ----
if not exist build mkdir build
cd build

REM Clean stale .obj files from previous builds — prevents phantom errors
REM where old .obj references symbols that no longer exist in source.
del /Q *.obj 2>nul
del /Q TreadVR.exe 2>nul

REM NOTE: do NOT wrap the whole set in quotes — paths with spaces
REM (e.g. "C:\Program Files\...") would break the quote pairing.
REM Quote each path individually inside the value instead.
set INCLUDE_FLAGS=/I..\include /I"%VIGEM_SDK%\include"
set LIB_FLAGS=/LIBPATH:"%VIGEM_SDK%\lib\x64" ViGEmClient.lib user32.lib hid.lib setupapi.lib advapi32.lib shell32.lib
REM No /std: or /Zc: flags needed — we use Win32 Interlocked functions
REM (InterlockedExchange, InterlockedExchangeAdd) instead of <stdatomic.h>.
REM This works on every MSVC version from VS 2005 onward, including the
REM VS 17/18 previews that broke C11 atomics support.
set CFLAGS=/O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /nologo /EHsc
set LFLAGS=/SUBSYSTEM:CONSOLE /NOLOGO /LTCG

echo [info] Compiling...
REM cl.exe limitation: when multiple .c files are passed in one invocation,
REM /Fo: can only specify an OUTPUT DIRECTORY (with trailing backslash),
REM not per-file names. cl.exe auto-names the .obj files after each source.
REM Since we already cd'd into build/, just omit /Fo entirely — cl.exe
REM defaults to writing .obj files to the current directory.
REM The /c flag (compile-only, no link) only needs to appear once.
cl.exe %CFLAGS% %INCLUDE_FLAGS% /c ^
    ..\src\main.c ^
    ..\src\mouse_input.c ^
    ..\src\kinematics.c ^
    ..\src\vigem_output.c ^
    ..\src\modes.c
if errorlevel 1 (
    echo [error] Compile failed.
    exit /b 1
)

echo [info] Linking...
link.exe %LFLAGS% /OUT:TreadVR.exe ^
    main.obj mouse_input.obj kinematics.obj vigem_output.obj modes.obj ^
    %LIB_FLAGS%
if errorlevel 1 (
    echo [error] Link failed.
    exit /b 1
)

echo.
echo [success] Built: build\TreadVR.exe
echo.

REM ---- Also build configure_hidhide.exe (optional, for HidHide integration) ----
echo [info] Building configure_hidhide.exe (optional)...
cl.exe /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /nologo /EHsc ^
    /Fe:configure_hidhide.exe ^
    ..\tools\configure_hidhide.c ^
    /link /SUBSYSTEM:CONSOLE /NOLOGO
if errorlevel 1 goto hidhide_build_failed
echo [info] Built: build\configure_hidhide.exe
goto hidhide_build_done

:hidhide_build_failed
echo [warning] configure_hidhide.exe build failed.
echo [warning] TreadVR still works but the H key will not function.
echo [warning] Build separately: cd tools then run build_configure_hidhide.bat

:hidhide_build_done
echo.
echo Next steps:
echo   1. Install ViGEmBus driver: run install_vigem.bat (or setup.bat)
echo   2. (Optional) Install Interception: run install_interception.bat
echo   3. (Optional) Install HidHide: run install_hidhide.bat
echo   4. Plug in 2 USB mice
echo   5. Run: build\TreadVR.exe --list     (verify both mice detected)
echo   6. Run: build\TreadVR.exe --reels --left 0 --right 1  (start daemon)
echo   7. For game isolation: add --interception flag (requires admin)
echo   8. In SteamVR: Settings ^> Controllers ^> Manage Controller Bindings
echo      Bind ThumbLY ^> Move/Locomotion, ThumbRX ^> Turn/Snap Turn
echo.
cd ..
endlocal
