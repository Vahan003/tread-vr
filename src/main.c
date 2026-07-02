/*
 * main.c — TreadVR daemon
 *
 * Pipeline:
 *
 *   [Device A] ─┐                              ┌─ ViGEm Xbox 360 ─→ SteamVR binding
 *               ├─ RawInput threads (Interlocked) ─┤
 *   [Device B] ─┘                              └─ (future: pipe to OpenVR driver)
 *
 * The merge is `InterlockedExchange` on each mouse's dx accumulator —
 * no locks, no waiting. The main loop snapshots, applies kinematics,
 * and pushes the result to ViGEm at 250 Hz.
 *
 * Modes:
 *   --reels (default)  2 treads → differential drive (linear + angular).
 *                      Uses kinematics.c unchanged. A.dx → vL, B.dx → vR.
 *   --mono             Single device → WASD (forward + strafe, no rotation).
 *                      Mouse Y → forward/back, mouse X → strafe.
 *                      Combines with --x (forward only) or --y (strafe only).
 *   --fpm              First-person movement. 2 treads → forward + rotation + strafe.
 *                      Strafe detected when one tread is still and the other moves.
 *   --stepper          2 treads → forward only (max-magnitude), bipedal walking.
 *
 * Flags:
 *   --demo             Single active device, A/B switching, verbose on.
 *   --x                With --mono only: forward/backward only.
 *   --y                With --mono only: strafe left/right only.
 *
 * Usage:
 *   TreadVR.exe                       Interactive picker (reels mode)
 *   TreadVR.exe --reels --left 0 --right 1
 *   TreadVR.exe --mono
 *   TreadVR.exe --mono --x --left 1
 *   TreadVR.exe --fpm --demo --left 1 --right 2
 *   TreadVR.exe --stepper --left 0 --right 1
 *   TreadVR.exe --list
 *   TreadVR.exe --help
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include <conio.h>

#include "config.h"
#include "mouse_input.h"
#include "kinematics.h"
#include "vigem_output.h"
#include "modes.h"

/* HidHide IOCTL codes — same as configure_hidhide.c */
#define HIDHIDE_CONTROL_DEVICE_W L"\\\\.\\HidHide"
/* HidHide IOCTL codes — must match configure_hidhide.c exactly.
 * From the official .NET API source (Nefarius.Drivers.HidHide).
 * Device type: 32769 (0x8001), Access: FILE_READ_DATA (0x1) */
#define HIDHIDE_DEVICE_TYPE     32769
#define HIDHIDE_FILE_READ_DATA  0x0001
#define IOCTL_HIDHIDE_GET_BLACKLIST   CTL_CODE(HIDHIDE_DEVICE_TYPE, 2050, METHOD_BUFFERED, HIDHIDE_FILE_READ_DATA)
#define IOCTL_HIDHIDE_GET_WHITELIST   CTL_CODE(HIDHIDE_DEVICE_TYPE, 2048, METHOD_BUFFERED, HIDHIDE_FILE_READ_DATA)

/* Check if HidHide driver is installed (control device can be opened). */
static int hidhide_is_installed(void) {
    HANDLE h = CreateFileW(HIDHIDE_CONTROL_DEVICE_W,
                           GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    CloseHandle(h);
    return 1;
}

/* Get the current HidHide blacklist as a wide multi-string.
 * Caller frees. Returns bytes, or 0 if empty/error. */
static DWORD hidhide_get_blacklist(wchar_t** outBuf) {
    HANDLE h = CreateFileW(HIDHIDE_CONTROL_DEVICE_W,
                           GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { *outBuf = NULL; return 0; }
    DWORD bytesReturned = 0;
    DeviceIoControl(h, IOCTL_HIDHIDE_GET_BLACKLIST, NULL, 0, NULL, 0, &bytesReturned, NULL);
    if (bytesReturned == 0) { CloseHandle(h); *outBuf = NULL; return 0; }
    wchar_t* buf = (wchar_t*)malloc(bytesReturned);
    if (!buf) { CloseHandle(h); *outBuf = NULL; return 0; }
    if (!DeviceIoControl(h, IOCTL_HIDHIDE_GET_BLACKLIST, NULL, 0, buf, bytesReturned, &bytesReturned, NULL)) {
        free(buf); CloseHandle(h); *outBuf = NULL; return 0;
    }
    CloseHandle(h);
    *outBuf = buf;
    return bytesReturned;
}

/* Get the current HidHide whitelist as a wide multi-string. */
static DWORD hidhide_get_whitelist(wchar_t** outBuf) {
    HANDLE h = CreateFileW(HIDHIDE_CONTROL_DEVICE_W,
                           GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { *outBuf = NULL; return 0; }
    DWORD bytesReturned = 0;
    DeviceIoControl(h, IOCTL_HIDHIDE_GET_WHITELIST, NULL, 0, NULL, 0, &bytesReturned, NULL);
    if (bytesReturned == 0) { CloseHandle(h); *outBuf = NULL; return 0; }
    wchar_t* buf = (wchar_t*)malloc(bytesReturned);
    if (!buf) { CloseHandle(h); *outBuf = NULL; return 0; }
    if (!DeviceIoControl(h, IOCTL_HIDHIDE_GET_WHITELIST, NULL, 0, buf, bytesReturned, &bytesReturned, NULL)) {
        free(buf); CloseHandle(h); *outBuf = NULL; return 0;
    }
    CloseHandle(h);
    *outBuf = buf;
    return bytesReturned;
}

/* Check if `instanceId` (UTF-8) is in the HidHide blacklist. */
static int hidhide_is_hidden(const char* instanceId) {
    wchar_t* blacklist = NULL;
    DWORD bytes = hidhide_get_blacklist(&blacklist);
    if (bytes == 0 || !blacklist) return 0;
    wchar_t idWide[512];
    MultiByteToWideChar(CP_UTF8, 0, instanceId, -1, idWide, 512);
    const wchar_t* p = blacklist;
    int found = 0;
    while (*p) {
        if (_wcsicmp(p, idWide) == 0) { found = 1; break; }
        p += wcslen(p) + 1;
    }
    free(blacklist);
    return found;
}

/* Check if `exePath` (UTF-8) is in the HidHide whitelist. */
static int hidhide_is_whitelisted(const char* exePath) {
    wchar_t* whitelist = NULL;
    DWORD bytes = hidhide_get_whitelist(&whitelist);
    if (bytes == 0 || !whitelist) return 0;
    wchar_t pathWide[1024];
    MultiByteToWideChar(CP_UTF8, 0, exePath, -1, pathWide, 1024);
    const wchar_t* p = whitelist;
    int found = 0;
    while (*p) {
        if (_wcsicmp(p, pathWide) == 0) { found = 1; break; }
        p += wcslen(p) + 1;
    }
    free(whitelist);
    return found;
}

/* Check HidHide state on startup. Prints informational notices.
 * Called after device enumeration and selection. */
static void hidhide_check_startup_status(void) {
    if (!hidhide_is_installed()) {
        printf("[hidhide] Driver not installed. Per-device mouse isolation unavailable.\n");
        printf("[hidhide] Run install_hidhide.bat to enable. See docs/HIDHIDE_SETUP.md.\n");
        return;
    }

    /* Get our own exe path */
    char exePath[1024] = {0};
    GetModuleFileNameA(NULL, exePath, sizeof(exePath));

    int self_whitelisted = hidhide_is_whitelisted(exePath);
    int any_hidden = 0;

    /* Check each selected device */
    int indices[2] = { g_device_a_index, g_device_b_index };
    for (int i = 0; i < 2; i++) {
        int idx = indices[i];
        if (idx < 0) continue;
        const char* instId = mice_get_instance_id(idx);
        if (!instId) continue;
        if (hidhide_is_hidden(instId)) {
            const char* label = (i == 0) ? "A" : "B";
            printf("[hidhide] Device %s is HIDDEN via HidHide: %s\n", label, instId);
            any_hidden = 1;
        }
    }

    if (any_hidden && !self_whitelisted) {
        printf("[hidhide] WARNING: Devices are hidden but TreadVR.exe is NOT whitelisted!\n");
        printf("[hidhide]   TreadVR won't be able to see the hidden mice.\n");
        printf("[hidhide]   Fix: configure_hidhide.exe whitelist \"%s\"\n", exePath);
    } else if (any_hidden && self_whitelisted) {
        printf("[hidhide] TreadVR.exe is whitelisted — hidden mice are visible to this daemon.\n");
    }
}

/* Forward declaration — defined below, used by hidhide_launch_config_tool */
static int find_configure_hidhide(char* outPath, size_t pathSize);

/* Launch configure_hidhide.exe in a new console window.
 * Looks for the tool in build/ subdirectory first, then current dir. */
static void hidhide_launch_config_tool(void) {
    char exePath[1024];
    if (find_configure_hidhide(exePath, sizeof(exePath)) != 0) {
        printf("[hidhide] configure_hidhide.exe not found.\n");
        printf("[hidhide] Build it first: cd tools then run build_configure_hidhide.bat\n");
        return;
    }

    /* Use system("start ...") to launch in a new console window.
     * The "start" command handles paths with spaces correctly,
     * and /k keeps the window open so the user can run more commands. */
    char syscmd[3072];
    /* start "title" cmd /k ""C:\path\configure_hidhide.exe" list"
     * The triple-quote nesting is necessary for CMD:
     *   - Outer quotes for the start command's title
     *   - Inner quotes for cmd /k's command line
     *   - Innermost quotes for the exe path with spaces */
    snprintf(syscmd, sizeof(syscmd),
             "start \"HidHide Config\" cmd /k \"\"%s\" list\"", exePath);
    system(syscmd);
    printf("[hidhide] Launched configure_hidhide in new window.\n");
}

static volatile int g_running = 1;
static int g_verbose = 0;
static int g_demo_mode = 0;
static int g_a_muted = 0;            /* demo mode: A muted (treated as 0 input) */
static int g_b_muted = 0;            /* demo mode: B muted (treated as 0 input) */
static int g_stats_device = 0;       /* demo mode: which device's stats to show (0=A, 1=B) */
static TreadMode g_mode = MODE_REELS;
static MonoAxis g_mono_axis = MONO_AXIS_BOTH;
static int g_use_interception = 0;   /* auto-set if DLL found + admin */
static VirtualDeviceType g_vdev_type = VDEV_XBOX360;

/* Runtime sensitivity values (defaults from config.h, overrideable via CLI
 * or S key sub-prompt). Changes take effect immediately on next frame. */
static float g_a_sens = TREAD_SENS_LEFT;
static float g_b_sens = TREAD_SENS_RIGHT;
static float g_master_sens = TREAD_SENSITIVITY_MASTER;
static float g_speed_sens = TREAD_SPEED_SENSITIVITY;

static BOOL WINAPI console_handler(DWORD ctrl) {
    switch (ctrl) {
        case CTRL_C_EVENT:
        case CTRL_CLOSE_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_LOGOFF_EVENT:
        case CTRL_SHUTDOWN_EVENT:
            g_running = 0;
            return TRUE;
    }
    return FALSE;
}

static void print_help(void) {
    printf(
        "TreadVR - Dual-mouse to virtual Xbox 360 controller for SteamVR\n"
        "\n"
        "Converts two USB mice (tread inputs) into a virtual Xbox 360 controller\n"
        "via ViGEmBus. Supports differential-drive kinematics (hoverboard style),\n"
        "multiple locomotion modes, runtime sensitivity adjustment, and optional\n"
        "game isolation via the Interception kernel driver.\n"
        "\n"
        "USAGE:\n"
        "  TreadVR.exe [mode] [flags] [options]\n"
        "\n"
        "MODES (mutually exclusive - pick exactly one):\n"
        "  --reels (default)  2 treads, differential drive (linear + angular)\n"
        "                      Mouse Y drives tread velocity. Both forward = straight,\n"
        "                      opposite = rotate in place.\n"
        "  --mono             Single device, WASD-style (forward + strafe, no rotation)\n"
        "                      Mouse Y = forward/back, Mouse X = strafe left/right.\n"
        "  --fpm              First-person movement (forward + rotation + strafe)\n"
        "                      Strafe when one tread still + other moves.\n"
        "  --stepper          Bipedal stepping (forward only, max-magnitude)\n"
        "                      Simulates alternating steps: planted + stepping tread.\n"
        "\n"
        "FLAGS:\n"
        "  --demo             Both devices active + runtime mute via A/B keys.\n"
        "                      Verbose ON by default. Press A/B to mute devices.\n"
        "  --interception     Use Interception driver - blocks games from seeing\n"
        "                      tread mice at kernel level. Requires admin (UAC prompt).\n"
        "                      Games using RawInput will NOT see tread mice.\n"
        "  --rawinput         Force RawInput mode (default). Override --interception.\n"
        "  --virtual_device <name>  Virtual device: xbox360|xbox_series|ds4|steam|generic\n"
        "  --x                With --mono only: forward/backward only (Y axis)\n"
        "  --y                With --mono only: strafe left/right only (X axis)\n"
        "\n"
        "OPTIONS:\n"
        "  --left <index>     Pre-select Device A (left tread) by index. Skip picker.\n"
        "  --right <index>    Pre-select Device B (right tread) by index. Skip picker.\n"
        "  --a_sens <value>   Device A sensitivity (default 1.0)\n"
        "  --b_sens <value>   Device B sensitivity (default 1.0)\n"
        "  --sens <value>     Master sensitivity multiplier (default 1.0)\n"
        "  --speed_sens <v>   Speed sensitivity (default 0.1, lower=slower walking)\n"
        "  --list             List all mouse devices and exit\n"
        "  --help             Show this help\n"
        "\n"
        "EXAMPLES:\n"
        "  TreadVR.exe                                  Reels, interactive device picker\n"
        "  TreadVR.exe --reels --left 0 --right 1       Reels, plug-and-play\n"
        "  TreadVR.exe --mono --left 1                  Mono, single device\n"
        "  TreadVR.exe --mono --x --left 1              Mono, forward-only\n"
        "  TreadVR.exe --fpm --demo --left 1 --right 2  FPM, demo mode\n"
        "  TreadVR.exe --stepper --left 0 --right 1     Stepper, plug-and-play\n"
        "  TreadVR.exe --reels --left 0 --right 1 --interception\n"
        "                                               Reels with game isolation (admin)\n"
        "  TreadVR.exe --reels --a_sens 1.3 --b_sens 0.8 --sens 1.1\n"
        "                                               Reels with custom sensitivity\n"
        "\n"
        "LIVE CONTROLS (while running):\n"
        "  ESC      Quit\n"
        "  A        Toggle Device A mute (demo mode only)\n"
        "  B        Toggle Device B mute (demo mode only)\n"
        "  Tab      Switch stats display A/B (demo mode only)\n"
        "  S        Adjust sensitivity live (sub-prompt)\n"
        "  L        Toggle mouse hide via HidHide (sub-prompt)\n"
        "  H        Launch configure_hidhide.exe in new window\n"
        "  I        Toggle between Interception and RawInput input modes\n"
        "  P        Cycle speed sensitivity (0.05 -> 0.1 -> 0.2 -> 0.3 -> 0.5)\n"
        "  R        Reset kinematics/smoothing state\n"
        "  V        Toggle verbose per-frame logging\n"
        "\n"
        "AXIS MAPPING:\n"
        "  Reels/FPM/Stepper: Mouse Y (negated) drives tread velocity.\n"
        "    Mouse forward (up) = tread forward. Mouse backward (down) = tread backward.\n"
        "    Device A = left tread (vL), Device B = right tread (vR).\n"
        "  Mono: Mouse Y = forward/back, Mouse X = strafe left/right.\n"
        "\n"
        "INPUT MODES:\n"
        "  RawInput (default): Reads mice via Windows RawInput API.\n"
        "    No admin required. Games CAN see tread mice via their own RawInput.\n"
        "  Interception: Reads mice via Interception kernel filter driver.\n"
        "    Requires admin + interception.dll. Games CANNOT see tread mice.\n"
        "    Events are swallowed before reaching mouclass.sys.\n"
        "    Toggle at runtime with 'I' key (requires admin).\n"
        "\n"
        "PREREQUISITES:\n"
        "  1. ViGEmBus driver: run install_vigem.bat\n"
        "  2. ViGEmClient SDK: build from source (github.com/nefarius/ViGEmClient)\n"
        "     Set VIGEM_CLIENT_SDK env var to SDK root.\n"
        "  3. Visual Studio 2022 with C++ build tools\n"
        "  4. (Optional) Interception: run install_interception.bat for game isolation\n"
        "  5. (Optional) HidHide: run install_hidhide.bat for device hiding\n"
        "\n"
        "STEAMVR SETUP:\n"
        "  Settings -> Controllers -> Manage Controller Bindings\n"
        "  Bind ThumbLY -> Move/Locomotion, ThumbRX -> Turn/Snap Turn,\n"
        "  ThumbLX -> Strafe (for FPM/MONO modes)\n"
        "\n"
        "CONFIGURATION:\n"
        "  All tunables in include/config.h. Edit, recompile, re-run.\n"
        "  Key constants: TREAD_GAIN, TREAD_DEADZONE, TREAD_IDLE_THRESHOLD,\n"
        "  TREAD_SMOOTH_TAU, TREAD_SENS_LEFT/RIGHT, TREAD_SENSITIVITY_MASTER\n"
        "\n"
    );
}

static int parse_index(const char* s) {
    if (!s || !s[0]) return -1;
    char* end = NULL;
    long v = strtol(s, &end, 10);
    if (*end != 0 || v < 0) return -1;
    return (int)v;
}

/* Parse a positive float from a string. Returns -1.0f on error. */
static float parse_float(const char* s) {
    if (!s || !s[0]) return -1.0f;
    char* end = NULL;
    float v = strtof(s, &end);
    if (*end != 0 || v < 0.0f) return -1.0f;
    return v;
}

static int prompt_for_index(const char* label, int allow_none, int exclude) {
    char buf[64];
    while (1) {
        if (allow_none) {
            printf("Pick %s [0-%d] (or 'n' for none): ", label, g_mouseCount - 1);
        } else {
            printf("Pick %s [0-%d]: ", label, g_mouseCount - 1);
        }
        fflush(stdout);

        if (!fgets(buf, sizeof(buf), stdin)) return -2;

        size_t len = strlen(buf);
        while (len > 0 && (buf[len-1] == '\n' || buf[len-1] == '\r')) {
            buf[--len] = 0;
        }

        if (allow_none && (buf[0] == 'n' || buf[0] == 'N') && buf[1] == 0) {
            return -1;
        }

        int idx = parse_index(buf);
        if (idx < 0 || idx >= g_mouseCount) {
            printf("  [error] Must be a number 0..%d. Try again.\n", g_mouseCount - 1);
            continue;
        }
        if (idx == exclude) {
            printf("  [error] Already picked for the other device. Choose a different one.\n");
            continue;
        }
        return idx;
    }
}

/* Live sensitivity adjustment sub-prompt. Blocks the main loop while open.
 * User picks which value to adjust (1=A, 2=B, 3=Master, 4=Done), then
 * enters a new float value. Changes take effect on next frame. */
static void sensitivity_subprompt(void) {
    /* Save current console mode and restore line buffering for input */
    HANDLE hStdin = GetStdHandle(STD_INPUT_HANDLE);
    DWORD oldMode;
    GetConsoleMode(hStdin, &oldMode);
    SetConsoleMode(hStdin, oldMode | ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT);

    /* In mono mode, only Device A + Master are relevant (no Device B) */
    int is_mono = (g_mode == MODE_MONO);
    int done_choice = is_mono ? 3 : 4;

    printf("\n[sens] === Sensitivity Adjustment ===\n");
    while (1) {
        printf("[sens] Current values:\n");
        printf("  1) Device A (left tread)   current: %.3f  (default %.3f)\n",
               g_a_sens, (float)TREAD_SENS_LEFT);
        if (!is_mono) {
            printf("  2) Device B (right tread)  current: %.3f  (default %.3f)\n",
                   g_b_sens, (float)TREAD_SENS_RIGHT);
            printf("  3) Master                  current: %.3f  (default %.3f)\n",
                   g_master_sens, (float)TREAD_SENSITIVITY_MASTER);
            printf("  4) Done (return to daemon)\n");
            printf("[sens] Pick [1-4]: ");
        } else {
            printf("  2) Master                  current: %.3f  (default %.3f)\n",
                   g_master_sens, (float)TREAD_SENSITIVITY_MASTER);
            printf("  3) Done (return to daemon)\n");
            printf("[sens] Pick [1-3]: ");
        }
        fflush(stdout);

        char buf[64];
        if (!fgets(buf, sizeof(buf), stdin)) break;
        size_t len = strlen(buf);
        while (len > 0 && (buf[len-1] == '\n' || buf[len-1] == '\r')) {
            buf[--len] = 0;
        }

        int choice = parse_index(buf);
        if (choice == done_choice) {
            printf("[sens] Returning to daemon.\n\n");
            break;
        }
        if (choice < 1 || choice > done_choice - 1) {
            printf("[sens] Invalid choice. Pick 1-%d.\n\n", done_choice);
            continue;
        }

        /* Map choice to which value to adjust.
         * Non-mono: 1=A, 2=B, 3=Master
         * Mono:     1=A, 2=Master (B doesn't exist) */
        const char* label;
        float current;
        int which;  /* 0=A, 1=B, 2=Master */
        if (is_mono) {
            which = (choice == 1) ? 0 : 2;
            label = (choice == 1) ? "Device A" : "Master";
            current = (choice == 1) ? g_a_sens : g_master_sens;
        } else {
            which = choice - 1;
            label = (choice == 1) ? "Device A"
                  : (choice == 2) ? "Device B"
                  : "Master";
            current = (choice == 1) ? g_a_sens
                    : (choice == 2) ? g_b_sens
                    : g_master_sens;
        }
        printf("[sens] New value for %s (current %.3f, blank to cancel): ",
               label, current);
        fflush(stdout);

        if (!fgets(buf, sizeof(buf), stdin)) break;
        len = strlen(buf);
        while (len > 0 && (buf[len-1] == '\n' || buf[len-1] == '\r')) {
            buf[--len] = 0;
        }
        if (len == 0) {
            printf("[sens] Cancelled.\n\n");
            continue;
        }

        float v = parse_float(buf);
        if (v < 0.0f) {
            printf("[sens] Invalid value. Must be a positive number.\n\n");
            continue;
        }

        float old = current;
        if (which == 0)      g_a_sens = v;
        else if (which == 1) g_b_sens = v;
        else                 g_master_sens = v;
        printf("[sens] %s sensitivity: %.3f -> %.3f\n\n", label, old, v);
    }

    /* Restore non-blocking console mode for the main loop */
    SetConsoleMode(hStdin, oldMode & ~ENABLE_ECHO_INPUT & ~ENABLE_LINE_INPUT);
}

/* Find configure_hidhide.exe — searches build/ and current dir.
 * Returns 0 and fills `outPath` if found, -1 if not found. */
static int find_configure_hidhide(char* outPath, size_t pathSize) {
    const char* candidates[] = {
        "build\\configure_hidhide.exe",
        "configure_hidhide.exe",
        "..\\build\\configure_hidhide.exe",
        NULL
    };
    for (int i = 0; candidates[i]; i++) {
        if (GetFileAttributesA(candidates[i]) != INVALID_FILE_ATTRIBUTES) {
            DWORD len = GetFullPathNameA(candidates[i], (DWORD)pathSize, outPath, NULL);
            if (len > 0 && len < pathSize) return 0;
        }
    }
    return -1;
}

/* Run configure_hidhide.exe with the given command-line args.
 * Returns the process exit code, or -1 if launch failed. */
static int run_configure_hidhide(const char* args) {
    char exePath[1024];
    if (find_configure_hidhide(exePath, sizeof(exePath)) != 0) {
        printf("[lock] configure_hidhide.exe not found.\n");
        printf("[lock] Build it first: cd tools then run build_configure_hidhide.bat\n");
        return -1;
    }

    char cmdLine[4096];
    snprintf(cmdLine, sizeof(cmdLine), "\"%s\" %s", exePath, args);

    /* Create pipes to capture the child's stdout and stderr.
     * This lets us see error messages from configure_hidhide.exe
     * (e.g., IOCTL failure reasons) even though it runs without its
     * own console window. */
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hChildStdoutRead = NULL, hChildStdoutWrite = NULL;
    HANDLE hChildStderrRead = NULL, hChildStderrWrite = NULL;
    CreatePipe(&hChildStdoutRead, &hChildStdoutWrite, &sa, 0);
    CreatePipe(&hChildStderrRead, &hChildStderrWrite, &sa, 0);
    SetHandleInformation(hChildStdoutRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hChildStderrRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si = {0};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hChildStdoutWrite;
    si.hStdError = hChildStderrWrite;
    si.hStdInput = NULL;
    PROCESS_INFORMATION pi = {0};

    if (!CreateProcessA(NULL, cmdLine, NULL, NULL, TRUE,
                        CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        printf("[lock] Failed to launch configure_hidhide.exe: %lu\n", GetLastError());
        CloseHandle(hChildStdoutRead); CloseHandle(hChildStdoutWrite);
        CloseHandle(hChildStderrRead); CloseHandle(hChildStderrWrite);
        return -1;
    }

    /* Close write ends in parent so ReadFile can detect EOF */
    CloseHandle(hChildStdoutWrite);
    CloseHandle(hChildStderrWrite);

    WaitForSingleObject(pi.hProcess, 10000);

    /* Read captured output and display it so the user can see errors */
    char buf[4096];
    DWORD bytesRead;

    /* Read stdout */
    while (PeekNamedPipe(hChildStdoutRead, NULL, 0, NULL, &bytesRead, NULL) && bytesRead > 0) {
        if (!ReadFile(hChildStdoutRead, buf, sizeof(buf) - 1, &bytesRead, NULL) || bytesRead == 0)
            break;
        buf[bytesRead] = 0;
        printf("%s", buf);
    }

    /* Read stderr */
    while (PeekNamedPipe(hChildStderrRead, NULL, 0, NULL, &bytesRead, NULL) && bytesRead > 0) {
        if (!ReadFile(hChildStderrRead, buf, sizeof(buf) - 1, &bytesRead, NULL) || bytesRead == 0)
            break;
        buf[bytesRead] = 0;
        printf("%s", buf);
    }

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(hChildStdoutRead);
    CloseHandle(hChildStderrRead);
    return (int)exitCode;
}

/* Live mouse hide/unhide sub-prompt (via HidHide).
 * Shows current hide state of each selected device, lets user toggle
 * by running configure_hidhide.exe hide/unhide. Uses "Hidden"/"Visible"
 * terminology. In mono mode, only Device A is shown. */
static void mouse_lock_subprompt(void) {
    HANDLE hStdin = GetStdHandle(STD_INPUT_HANDLE);
    DWORD oldMode;
    GetConsoleMode(hStdin, &oldMode);
    SetConsoleMode(hStdin, oldMode | ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT);

    if (!hidhide_is_installed()) {
        printf("\n[lock] HidHide driver not installed.\n");
        printf("[lock] Run install_hidhide.bat first, then reboot.\n");
        printf("[lock] See docs/HIDHIDE_SETUP.md for details.\n\n");
        SetConsoleMode(hStdin, oldMode & ~ENABLE_ECHO_INPUT & ~ENABLE_LINE_INPUT);
        return;
    }

    int is_mono = (g_mode == MODE_MONO);
    int done_choice = is_mono ? 3 : 4;

    printf("\n[lock] === Mouse Hide State (via HidHide) ===\n");
    while (1) {
        /* Query current hide state for each device */
        int a_hidden = 0, b_hidden = 0;
        if (g_device_a_index >= 0) {
            const char* id = mice_get_instance_id(g_device_a_index);
            if (id) a_hidden = hidhide_is_hidden(id);
        }
        if (!is_mono && g_device_b_index >= 0) {
            const char* id = mice_get_instance_id(g_device_b_index);
            if (id) b_hidden = hidhide_is_hidden(id);
        }

        printf("[lock] Current state:\n");
        if (g_device_a_index >= 0) {
            printf("  Device A: %s  (%s)\n",
                   a_hidden ? "Hidden" : "Visible",
                   g_mice[g_device_a_index].deviceName);
        }
        if (!is_mono && g_device_b_index >= 0) {
            printf("  Device B: %s  (%s)\n",
                   b_hidden ? "Hidden" : "Visible",
                   g_mice[g_device_b_index].deviceName);
        }
        printf("[lock] Pick:\n");
        printf("  1) Toggle Device A\n");
        if (!is_mono) {
            printf("  2) Toggle Device B\n");
            printf("  3) Whitelist TreadVR.exe (required for hidden mice to work)\n");
            printf("  4) Done\n");
            printf("[lock] Pick [1-4]: ");
        } else {
            printf("  2) Whitelist TreadVR.exe (required for hidden mice to work)\n");
            printf("  3) Done\n");
            printf("[lock] Pick [1-3]: ");
        }
        fflush(stdout);

        char buf[64];
        if (!fgets(buf, sizeof(buf), stdin)) break;
        size_t len = strlen(buf);
        while (len > 0 && (buf[len-1] == '\n' || buf[len-1] == '\r')) {
            buf[--len] = 0;
        }

        int choice = parse_index(buf);
        if (choice == done_choice) {
            printf("[lock] Returning to daemon.\n\n");
            break;
        }
        if (choice < 1 || choice > done_choice - 1) {
            printf("[lock] Invalid choice. Pick 1-%d.\n\n", done_choice);
            continue;
        }

        /* Determine what the choice means based on mono/non-mono:
         * Non-mono: 1=A, 2=B, 3=Whitelist, 4=Done
         * Mono:     1=A, 2=Whitelist, 3=Done */
        int whitelist_choice = is_mono ? 2 : 3;
        if (choice == whitelist_choice) {
            /* Whitelist TreadVR.exe */
            char exePath[1024] = {0};
            GetModuleFileNameA(NULL, exePath, sizeof(exePath));
            char args[2048];
            snprintf(args, sizeof(args), "whitelist \"%s\"", exePath);
            printf("[lock] Running: configure_hidhide.exe %s\n", args);
            int rc = run_configure_hidhide(args);
            if (rc == 0) {
                printf("[lock] TreadVR.exe is now whitelisted.\n\n");
                printf("[lock] IMPORTANT: Restart TreadVR for the whitelist to take effect.\n");
                printf("[lock] Hidden mice will be invisible to TreadVR until you restart.\n\n");
            } else {
                printf("[lock] FAILED (exit code %d).\n\n", rc);
            }
            continue;
        }

        /* It's a device toggle (choice 1 or 2 in non-mono, choice 1 in mono) */
        int device_index = (choice == 1) ? g_device_a_index : g_device_b_index;
        if (device_index < 0) {
            printf("[lock] Device not selected.\n\n");
            continue;
        }
        const char* instId = mice_get_instance_id(device_index);
        if (!instId) {
            printf("[lock] Could not get device instance ID.\n\n");
            continue;
        }

        int currently_hidden = hidhide_is_hidden(instId);
        const char* label = (choice == 1) ? "A" : "B";

        char args[2048];
        const char* action = currently_hidden ? "unhide" : "hide";
        snprintf(args, sizeof(args), "%s \"%s\"", action, instId);

        printf("[lock] Running: configure_hidhide.exe %s\n", args);
        int rc = run_configure_hidhide(args);
        if (rc == 0) {
            printf("[lock] Success — Device %s is now %s\n\n",
                   label, currently_hidden ? "Visible" : "Hidden");
            /* Check if TreadVR is whitelisted — warn if not */
            char exePath[1024] = {0};
            GetModuleFileNameA(NULL, exePath, sizeof(exePath));
            if (!hidhide_is_whitelisted(exePath)) {
                printf("[lock] WARNING: TreadVR.exe is NOT whitelisted!\n");
                printf("[lock] Hidden mice will be invisible to TreadVR too.\n");
                printf("[lock] Select option %d to whitelist TreadVR.exe.\n\n", whitelist_choice);
            }
        } else {
            printf("[lock] FAILED (exit code %d). Device %s state unchanged.\n\n",
                   rc, label);
        }
    }

    SetConsoleMode(hStdin, oldMode & ~ENABLE_ECHO_INPUT & ~ENABLE_LINE_INPUT);
}

/* Check if the current process has administrator privileges. */
static int is_running_as_admin(void) {
    BOOL elevated = FALSE;
    HANDLE hToken = NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
        TOKEN_ELEVATION elev;
        DWORD size = sizeof(elev);
        if (GetTokenInformation(hToken, TokenElevation, &elev, sizeof(elev), &size)) {
            elevated = elev.TokenIsElevated;
        }
    }
    if (hToken) CloseHandle(hToken);
    return elevated ? 1 : 0;
}

/* Relaunch the current process with admin privileges (UAC prompt).
 * The current process exits after launching the elevated one. */
static void relaunch_as_admin(int argc, char** argv) {
    char exePath[MAX_PATH];
    GetModuleFileNameA(NULL, exePath, MAX_PATH);

    /* Build command line from all arguments */
    char cmdline[4096] = {0};
    snprintf(cmdline, sizeof(cmdline), "\"%s\"", exePath);
    for (int i = 1; i < argc; i++) {
        strcat_s(cmdline, sizeof(cmdline), " ");
        strcat_s(cmdline, sizeof(cmdline), argv[i]);
    }

    SHELLEXECUTEINFOA sei = {0};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = "runas";
    sei.lpFile = exePath;
    sei.lpParameters = cmdline + strlen(exePath) + 2;  /* skip "exePath" */
    sei.nShow = SW_SHOWNORMAL;

    if (ShellExecuteExA(&sei)) {
        printf("[admin] Relaunching with Administrator privileges...\n");
        CloseHandle(sei.hProcess);
    } else {
        fprintf(stderr, "[admin] UAC elevation failed: %lu\n", GetLastError());
        fprintf(stderr, "[admin] Please run TreadVR as Administrator manually.\n");
    }
    ExitProcess(0);
}

int main(int argc, char** argv) {
    int list_only = 0;
    int left_arg = -1;
    int right_arg = -1;
    int mode_count = 0;       /* count of mode flags provided (must be <= 1) */

    for (int i = 1; i < argc; i++) {
        if (!_stricmp(argv[i], "--help") || !_stricmp(argv[i], "-h")) {
            print_help();
            return 0;
        } else if (!_stricmp(argv[i], "--list")) {
            list_only = 1;
        } else if (!_stricmp(argv[i], "--demo")) {
            g_demo_mode = 1;
        } else if (!_stricmp(argv[i], "--interception")) {
            g_use_interception = 1;
        } else if (!_stricmp(argv[i], "--rawinput")) {
            g_use_interception = 0;  /* force RawInput mode */
        } else if (!_stricmp(argv[i], "--virtual_device") && i + 1 < argc) {
            int vdev = vdev_parse(argv[++i]);
            if (vdev < 0) {
                fprintf(stderr, "Unknown virtual device: %s\n", argv[i]);
                return 1;
            }
            g_vdev_type = (VirtualDeviceType)vdev;
        } else if (!_stricmp(argv[i], "--reels")) {
            g_mode = MODE_REELS; mode_count++;
        } else if (!_stricmp(argv[i], "--mono")) {
            g_mode = MODE_MONO; mode_count++;
        } else if (!_stricmp(argv[i], "--fpm")) {
            g_mode = MODE_FPM; mode_count++;
        } else if (!_stricmp(argv[i], "--stepper")) {
            g_mode = MODE_STEPPER; mode_count++;
        } else if (!_stricmp(argv[i], "--x")) {
            g_mono_axis = MONO_AXIS_X;
        } else if (!_stricmp(argv[i], "--y")) {
            g_mono_axis = MONO_AXIS_Y;
        } else if (!_stricmp(argv[i], "--left") && i + 1 < argc) {
            left_arg = parse_index(argv[++i]);
            if (left_arg < 0) {
                fprintf(stderr, "Invalid --left value: %s\n", argv[i]);
                return 1;
            }
        } else if (!_stricmp(argv[i], "--right") && i + 1 < argc) {
            right_arg = parse_index(argv[++i]);
            if (right_arg < 0) {
                fprintf(stderr, "Invalid --right value: %s\n", argv[i]);
                return 1;
            }
        } else if (!_stricmp(argv[i], "--a_sens") && i + 1 < argc) {
            float v = parse_float(argv[++i]);
            if (v < 0.0f) {
                fprintf(stderr, "Invalid --a_sens value: %s\n", argv[i]);
                return 1;
            }
            g_a_sens = v;
        } else if (!_stricmp(argv[i], "--b_sens") && i + 1 < argc) {
            float v = parse_float(argv[++i]);
            if (v < 0.0f) {
                fprintf(stderr, "Invalid --b_sens value: %s\n", argv[i]);
                return 1;
            }
            g_b_sens = v;
        } else if (!_stricmp(argv[i], "--sens") && i + 1 < argc) {
            float v = parse_float(argv[++i]);
            if (v < 0.0f) {
                fprintf(stderr, "Invalid --sens value: %s\n", argv[i]);
                return 1;
            }
            g_master_sens = v;
        } else if (!_stricmp(argv[i], "--speed_sens") && i + 1 < argc) {
            float v = parse_float(argv[++i]);
            if (v < 0.0f) {
                fprintf(stderr, "Invalid --speed_sens value: %s\n", argv[i]);
                return 1;
            }
            g_speed_sens = v;
        } else if (!_stricmp(argv[i], "--mouse_lock") ||
                   !_stricmp(argv[i], "--a_mouse_lock") ||
                   !_stricmp(argv[i], "--b_mouse_lock")) {
            fprintf(stderr, "[warning] %s is deprecated. Use HidHide + L key instead.\n", argv[i]);
        } else {
            fprintf(stderr, "Unknown argument: %s\n", argv[i]);
            print_help();
            return 1;
        }
    }

    /* ---- Validation ---- */
    if (mode_count > 1) {
        fprintf(stderr, "Error: modes are mutually exclusive. Pick ONE of "
                        "--reels, --mono, --fpm, --stepper.\n");
        return 1;
    }

    /* If --interception was explicitly requested, elevate BEFORE any user
     * interaction (device picker). This prevents the picker from running
     * twice (once in non-admin, once in admin). */
    {
        int saw_interception_flag = 0;
        int saw_rawinput_flag = 0;
        for (int i = 1; i < argc; i++) {
            if (!_stricmp(argv[i], "--interception")) saw_interception_flag = 1;
            if (!_stricmp(argv[i], "--rawinput")) saw_rawinput_flag = 1;
        }
        if (saw_rawinput_flag) {
            g_use_interception = 0;
        } else if (saw_interception_flag) {
            g_use_interception = 1;
        } else {
            g_use_interception = 0;  /* default: RawInput */
        }
    }

    if (g_use_interception && !is_running_as_admin()) {
        printf("[interception] Admin privileges required for --interception.\n");
        printf("[interception] Relaunching with UAC elevation...\n");
        relaunch_as_admin(argc, argv);
        return 0;  /* never reached */
    }

    if (g_mono_axis != MONO_AXIS_BOTH && g_mode != MODE_MONO) {
        fprintf(stderr, "Error: --x and --y require --mono mode.\n");
        return 1;
    }

    if (g_mono_axis == MONO_AXIS_X && g_mono_axis == MONO_AXIS_Y) {
        /* unreachable but kept for clarity */
        fprintf(stderr, "Error: --x and --y are mutually exclusive.\n");
        return 1;
    }

    /* Track if both --x and --y were provided (we can't detect via enum) */
    int saw_x = 0, saw_y = 0;
    for (int i = 1; i < argc; i++) {
        if (!_stricmp(argv[i], "--x")) saw_x = 1;
        if (!_stricmp(argv[i], "--y")) saw_y = 1;
    }
    if (saw_x && saw_y) {
        fprintf(stderr, "Error: --x and --y are mutually exclusive.\n");
        return 1;
    }

    printf("=== TreadVR ===  mode=%s%s%s%s\n\n",
           mode_name(g_mode),
           g_demo_mode ? " (DEMO)" : "",
           (g_mode == MODE_MONO && g_mono_axis != MONO_AXIS_BOTH) ? " " : "",
           (g_mode == MODE_MONO && g_mono_axis != MONO_AXIS_BOTH) ? mono_axis_name(g_mono_axis) : "");

    /* 0. Virtual device picker (if no --virtual_device flag given) */
    {
        int saw_vdev = 0;
        for (int i = 1; i < argc; i++) {
            if (!_stricmp(argv[i], "--virtual_device")) saw_vdev = 1;
        }
        if (!saw_vdev && !list_only) {
            printf("Select virtual device:\n");
            printf("  [0] Xbox 360 (default, widest support)\n");
            printf("  [1] Xbox Series S/X\n");
            printf("  [2] DualShock 4\n");
            printf("  [3] Steam Controller (stub)\n");
            printf("  [4] Generic DirectInput (stub)\n");
            printf("Pick [0-4] (Enter=xbox360): ");
            fflush(stdout);
            char vbuf[16];
            if (fgets(vbuf, sizeof(vbuf), stdin)) {
                size_t vlen = strlen(vbuf);
                while (vlen > 0 && (vbuf[vlen-1]=='\n'||vbuf[vlen-1]=='\r')) vbuf[--vlen]=0;
                if (vlen > 0) {
                    int vi = parse_index(vbuf);
                    if (vi >= 0 && vi <= 4) g_vdev_type = (VirtualDeviceType)vi;
                }
            }
            printf("  Selected: %s\n\n", vdev_name(g_vdev_type));
        }
    }

    /* 1. Enumerate mice */
    printf("[1/4] Enumerating mouse devices...\n");
    int n = mice_enumerate();
    if (n == 0) {
        fprintf(stderr, "No mice found.\n");
        return 1;
    }
    printf("\nFound %d mouse device(s).\n\n", n);

    if (list_only) {
        printf("Exiting (--list).\n");
        return 0;
    }

    /* 2. Pick devices based on mode and flags */
    if (g_demo_mode) {
        printf("DEMO MODE: One device active at a time.\n");
        printf("  Verbose logging is ON by default (press 'V' to toggle).\n\n");

        if (g_mode == MODE_MONO) {
            /* Mono: only Device A needed */
            if (left_arg >= 0) {
                if (left_arg >= g_mouseCount) {
                    fprintf(stderr, "--left index %d out of range\n", left_arg);
                    return 1;
                }
                g_device_a_index = left_arg;
            } else {
                g_device_a_index = prompt_for_index("Device A", 0, -1);
                if (g_device_a_index < 0) {
                    fprintf(stderr, "Device A is required.\n");
                    return 1;
                }
            }
            g_device_b_index = -1;
        } else {
            /* Reels/FPM/Stepper in demo: both A and B optional, at least one required.
             * User can pick 'n' for either, to test just one tread. */
            if (left_arg >= 0) {
                if (left_arg >= g_mouseCount) {
                    fprintf(stderr, "--left index %d out of range\n", left_arg);
                    return 1;
                }
                g_device_a_index = left_arg;
            } else {
                g_device_a_index = prompt_for_index("Device A", 1, -1);
            }
            if (right_arg >= 0) {
                if (right_arg >= g_mouseCount) {
                    fprintf(stderr, "--right index %d out of range\n", right_arg);
                    return 1;
                }
                if (right_arg == g_device_a_index) {
                    fprintf(stderr, "--right cannot equal --left\n");
                    return 1;
                }
                g_device_b_index = right_arg;
            } else {
                int exclude = (g_device_a_index >= 0) ? g_device_a_index : -1;
                g_device_b_index = prompt_for_index("Device B", 1, exclude);
            }
            /* Validate at least one device was picked */
            if (g_device_a_index < 0 && g_device_b_index < 0) {
                fprintf(stderr, "At least one device must be selected in demo mode.\n");
                return 1;
            }
        }

        /* Demo mode mute state: picked devices start unmuted (active).
         * 'n' (none) devices are treated as 0 input — equivalent to permanently muted.
         * Tab stats display starts on A (if A exists) or B (if A is 'n'). */
        g_a_muted = 0;
        g_b_muted = 0;
        g_stats_device = (g_device_a_index >= 0) ? 0 : 1;
        g_verbose = DEMO_MODE_DEFAULT_VERBOSE;
    } else {
        /* Non-demo mode */
        if (g_mode == MODE_MONO) {
            /* Mono: only Device A */
            if (left_arg >= 0) {
                if (left_arg >= g_mouseCount) {
                    fprintf(stderr, "--left index %d out of range\n", left_arg);
                    return 1;
                }
                g_device_a_index = left_arg;
            } else {
                g_device_a_index = prompt_for_index("Device A", 0, -1);
                if (g_device_a_index < 0) {
                    fprintf(stderr, "Device A is required.\n");
                    return 1;
                }
            }
            g_device_b_index = -1;
        } else {
            /* Reels/FPM/Stepper: both required */
            if (left_arg >= 0 && right_arg >= 0) {
                if (left_arg >= g_mouseCount || right_arg >= g_mouseCount) {
                    fprintf(stderr, "Device index out of range\n");
                    return 1;
                }
                if (left_arg == right_arg) {
                    fprintf(stderr, "--left and --right cannot be the same\n");
                    return 1;
                }
                g_device_a_index = left_arg;
                g_device_b_index = right_arg;
            } else if (left_arg >= 0 || right_arg >= 0) {
                fprintf(stderr, "Both --left AND --right required to skip picker.\n");
                return 1;
            } else {
                if (g_mouseCount < 2) {
                    fprintf(stderr, "Only %d mouse device(s). Need 2 for %s mode.\n"
                            "Try --demo for single-mouse testing.\n",
                            g_mouseCount, mode_name(g_mode));
                    return 1;
                }
                g_device_a_index = prompt_for_index("Device A", 0, -1);
                if (g_device_a_index < 0) {
                    fprintf(stderr, "Device A is required.\n");
                    return 1;
                }
                g_device_b_index = prompt_for_index("Device B", 0, g_device_a_index);
                if (g_device_b_index < 0) {
                    fprintf(stderr, "Device B is required.\n");
                    return 1;
                }
            }
        }
    }

    printf("\n");
    if (g_mode == MODE_MONO) {
        /* Mono mode only uses Device A — don't show B */
        if (g_device_a_index >= 0) {
            printf("  Device A (mono input): [%d] %s\n", g_device_a_index,
                   g_mice[g_device_a_index].deviceName);
        } else {
            printf("  Device A: (none)\n");
        }
    } else {
        if (g_device_a_index >= 0) {
            printf("  Device A: [%d] %s\n", g_device_a_index,
                   g_mice[g_device_a_index].deviceName);
        } else {
            printf("  Device A: (none)\n");
        }
        if (g_device_b_index >= 0) {
            printf("  Device B: [%d] %s\n", g_device_b_index,
                   g_mice[g_device_b_index].deviceName);
        } else {
            printf("  Device B: (none)\n");
        }
    }
    if (g_demo_mode) {
        const char* a_state = (g_device_a_index < 0) ? "(none)"
                            : g_a_muted ? "muted" : "active";
        const char* b_state = (g_device_b_index < 0) ? "(none)"
                            : g_b_muted ? "muted" : "active";
        printf("  Stats display: Device %s\n",
               g_stats_device == 0 ? "A" : "B");
        printf("  Device A: %s | Device B: %s\n", a_state, b_state);
        printf("  (Press A/B to toggle mute, Tab to switch stats display)\n");
    }
    printf("\n");

    /* Check HidHide state — print notices if devices are hidden or
     * if TreadVR.exe isn't whitelisted. Informational only. */
    hidhide_check_startup_status();
    printf("\n");

    /* 3. Start input pump
     * g_use_interception was already set during validation (before device picker).
     * If --interception was used, we're already admin at this point.
     */
    if (g_use_interception && !mice_is_interception_available()) {
        fprintf(stderr, "[interception] interception.dll not found.\n");
        fprintf(stderr, "[interception] Run install_interception.bat.\n");
        fprintf(stderr, "[interception] Falling back to RawInput.\n\n");
        g_use_interception = 0;
    }

    /* Start the appropriate pump */
    if (g_use_interception) {
        printf("[2/4] Starting Interception pump (kernel-level event capture)...\n");
        if (mice_start_interception() != 0) {
            fprintf(stderr, "[interception] Failed to start. Falling back to RawInput.\n");
            g_use_interception = 0;
        }
    }

    if (!g_use_interception) {
        printf("[2/4] Starting RawInput pump...\n");
        if (mice_start_all() != 0) {
            fprintf(stderr, "Failed to start mouse threads.\n");
            return 1;
        }
    }

    /* 4. Initialize ViGEm */
    printf("\n[3/4] Creating virtual controller (%s)...\n", vdev_name(g_vdev_type));
    if (vigem_init(g_vdev_type) != 0) {
        fprintf(stderr, "Failed to initialize ViGEm. Aborting.\n");
        mice_stop_all();
        return 1;
    }

    /* 5. Main loop */
    printf("\n[4/4] Running at %d Hz.  mode=%s%s  Press ESC to quit.\n",
           LOOP_HZ, mode_name(g_mode), g_demo_mode ? " (demo)" : "");
    printf("      Sensitivity: A=%.3f  B=%.3f  Master=%.3f  Speed=%.3f\n",
           g_a_sens, g_b_sens, g_master_sens, g_speed_sens);
    printf("      Input mode:  %s%s\n",
           g_use_interception ? "Interception (kernel-level)" : "RawInput",
           g_use_interception ? " [ADMIN]" : "");
    if (g_demo_mode) {
        printf("      Press 'A'/'B' to toggle device mute, 'Tab' to switch stats,\n");
        printf("      'S' sens, 'L' lock, 'H' HidHide, 'I' input, 'P' speed, 'R' reset, 'V' verbose.\n");
    } else {
        printf("      Press 'S' sens, 'L' lock, 'H' HidHide, 'I' input, 'P' speed, 'R' reset, 'V' verbose.\n");
    }
    printf("\n");

    SetConsoleCtrlHandler(console_handler, TRUE);

    HANDLE hStdin = GetStdHandle(STD_INPUT_HANDLE);
    DWORD oldMode;
    GetConsoleMode(hStdin, &oldMode);
    SetConsoleMode(hStdin, oldMode & ~ENABLE_ECHO_INPUT & ~ENABLE_LINE_INPUT);

    const float dt = 1.0f / (float)LOOP_HZ;
    const DWORD sleepMs = 1000 / LOOP_HZ;

    LARGE_INTEGER freq, t_start, t_now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t_start);

    int frame = 0;
    while (g_running) {
        if (_kbhit()) {
            int c = _getch();
            /* Tab key: Windows sends 0x09 directly (no escape sequence prefix) */
            if (c == 0x09) {
                if (g_demo_mode) {
                    /* Cycle stats display: A → B → A → B
                     * Only switches if both devices exist; if only one exists,
                     * stay on that one. */
                    if (g_device_a_index >= 0 && g_device_b_index >= 0) {
                        g_stats_device = !g_stats_device;
                        printf("[stats] Display: Device %s\n",
                               g_stats_device == 0 ? "A" : "B");
                    } else if (g_device_a_index >= 0) {
                        g_stats_device = 0;
                        printf("[stats] Display: Device A (B not selected)\n");
                    } else {
                        g_stats_device = 1;
                        printf("[stats] Display: Device B (A not selected)\n");
                    }
                } else {
                    printf("[stats] Tab is demo-mode only\n");
                }
                continue;
            }

            switch (c) {
                case 27: /* ESC */
                    g_running = 0;
                    break;
                case 'a': case 'A':
                    if (g_demo_mode) {
                        if (g_device_a_index >= 0) {
                            g_a_muted = !g_a_muted;
                            kinematics_reset();
                            modes_reset();
                            printf("[mute] Device A: %s\n",
                                   g_a_muted ? "MUTED" : "ACTIVE");
                        } else {
                            printf("[mute] Device A not selected\n");
                        }
                    }
                    break;
                case 'b': case 'B':
                    if (g_demo_mode) {
                        if (g_device_b_index >= 0) {
                            g_b_muted = !g_b_muted;
                            kinematics_reset();
                            modes_reset();
                            printf("[mute] Device B: %s\n",
                                   g_b_muted ? "MUTED" : "ACTIVE");
                        } else {
                            printf("[mute] Device B not selected\n");
                        }
                    }
                    break;
                case 's': case 'S':
                    /* Live sensitivity adjustment sub-prompt.
                     * Blocks the main loop while open. Changes take effect
                     * immediately on next frame after returning. */
                    sensitivity_subprompt();
                    break;
                case 'l': case 'L':
                    /* Live mouse lock toggle sub-prompt.
                     * Blocks the main loop while open. Lock state takes
                     * effect immediately on next frame. */
                    mouse_lock_subprompt();
                    break;
                case 'p': case 'P':
                    /* Cycle speed sensitivity: 0.05 -> 0.1 -> 0.2 -> 0.3 -> 0.5 -> 0.05 */
                    if (g_speed_sens < 0.07f) g_speed_sens = 0.1f;
                    else if (g_speed_sens < 0.15f) g_speed_sens = 0.2f;
                    else if (g_speed_sens < 0.25f) g_speed_sens = 0.3f;
                    else if (g_speed_sens < 0.4f) g_speed_sens = 0.5f;
                    else g_speed_sens = 0.05f;
                    printf("[speed] Speed sensitivity: %.3f\n", g_speed_sens);
                    break;
                case 'r': case 'R':
                    kinematics_reset();
                    modes_reset();
                    printf("[reset] smoothing state cleared\n");
                    break;
                case 'v': case 'V':
                    g_verbose = !g_verbose;
                    printf("[verbose] %s\n", g_verbose ? "ON" : "OFF");
                    break;
                case 'h': case 'H':
                    /* Launch configure_hidhide.exe in a new console window */
                    hidhide_launch_config_tool();
                    break;
                case 'i': case 'I':
                    /* Toggle between Interception and RawInput input modes.
                     * Stops the current pump, starts the other. */
                    if (g_use_interception) {
                        /* Switch to RawInput */
                        printf("[mode] Switching from Interception to RawInput...\n");
                        mice_stop_interception();
                        kinematics_reset();
                        modes_reset();
                        if (mice_start_all() == 0) {
                            g_use_interception = 0;
                            printf("[mode] Now using RawInput.\n");
                        } else {
                            printf("[mode] RawInput failed! Restarting Interception...\n");
                            mice_start_interception();
                        }
                    } else {
                        /* Switch to Interception — requires admin + DLL */
                        if (!is_running_as_admin()) {
                            printf("[mode] Cannot switch to Interception: not running as admin.\n");
                            printf("[mode] Restart TreadVR as Administrator for Interception.\n");
                        } else if (!mice_is_interception_available()) {
                            printf("[mode] Cannot switch to Interception: interception.dll not found.\n");
                            printf("[mode] Run install_interception.bat to install.\n");
                        } else {
                            printf("[mode] Switching from RawInput to Interception...\n");
                            mice_stop_all();
                            kinematics_reset();
                            modes_reset();
                            if (mice_start_interception() == 0) {
                                g_use_interception = 1;
                                printf("[mode] Now using Interception (kernel-level).\n");
                            } else {
                                printf("[mode] Interception failed! Restarting RawInput...\n");
                                mice_start_all();
                            }
                        }
                    }
                    break;
            }
        }

        /* Snapshot deltas from selected devices */
        long dxA = 0, dyA = 0, dxB = 0, dyB = 0;
        if (g_device_a_index >= 0) {
            dxA = mouse_snapshot_dx(&g_mice[g_device_a_index]);
            dyA = mouse_snapshot_dy(&g_mice[g_device_a_index]);
        }
        if (g_device_b_index >= 0) {
            dxB = mouse_snapshot_dx(&g_mice[g_device_b_index]);
            dyB = mouse_snapshot_dy(&g_mice[g_device_b_index]);
        }

        /* Dispatch to mode-specific processing */
        if (g_mode == MODE_REELS) {
            /* REELS: use existing kinematics.c (base code untouched)
             * Axis mapping (consistent across demo and non-demo):
             *   Mouse Y (negated) drives tread velocity.
             *   Mouse forward (up, negative dy) → positive v → tread forward.
             *   Mouse backward (down, positive dy) → negative v → tread backward.
             * Device A is always the LEFT tread (vL), Device B is always the RIGHT (vR).
             *
             * Non-demo: both mice feed their respective treads simultaneously.
             * Demo: same as non-demo, except muted devices contribute 0.
             *   'n' (none) at picker = device doesn't exist = always 0.
             *   Pressing A/B at runtime toggles mute state.
             *   Default: both unmuted (identical to non-demo). */
            float vL_raw, vR_raw;
            if (g_demo_mode) {
                /* Muted devices contribute 0; unmuted devices feed their tread */
                vL_raw = g_a_muted ? 0.0f : -(float)dyA;
                vR_raw = g_b_muted ? 0.0f : -(float)dyB;
            } else {
                vL_raw = -(float)dyA;
                vR_raw = -(float)dyB;
            }
            TreadOutput out = kinematics_update(vL_raw, vR_raw,
                                                g_a_sens, g_b_sens, g_master_sens,
                                                g_speed_sens,
                                                dt);
            vigem_emit(out.linear, out.angular);

            if (g_verbose && (frame % 60) == 0) {
                QueryPerformanceCounter(&t_now);
                double elapsed = (double)(t_now.QuadPart - t_start.QuadPart) / freq.QuadPart;
                const char* stats = g_demo_mode
                    ? (g_stats_device == 0 ? "A" : "B") : "AB";
                printf("[t=%.2f][%s][REELS] dxA=%5ld dyA=%5ld dxB=%5ld dyB=%5ld | "
                       "lin=%+.3f ang=%+.3f\n",
                       elapsed, stats, dxA, dyA, dxB, dyB,
                       out.linear, out.angular);
            }
        } else {
            /* MONO / FPM / STEPPER: use modes.c.
             * In demo mode, pass mute state via a synthetic "active_is_a"-style
             * flag: modes.c uses active_is_a to pick which device's dx/dy feed
             * the mode. We translate: in demo, mono uses the non-muted device
             * (or device A if both are unmuted). For FPM/STEPPER, mute is
             * applied by zeroing dyA/dyB before passing in. */
            float dxA_eff = (g_demo_mode && g_a_muted) ? 0.0f : (float)dxA;
            float dyA_eff = (g_demo_mode && g_a_muted) ? 0.0f : (float)dyA;
            float dxB_eff = (g_demo_mode && g_b_muted) ? 0.0f : (float)dxB;
            float dyB_eff = (g_demo_mode && g_b_muted) ? 0.0f : (float)dyB;

            AxisOutput out = modes_update(g_mode, g_mono_axis,
                                          dxA_eff, dyA_eff,
                                          dxB_eff, dyB_eff,
                                          g_stats_device == 0, g_demo_mode,
                                          g_a_sens, g_b_sens, g_master_sens,
                                          g_speed_sens,
                                          dt);
            vigem_emit_axes(out.lx, out.ly, out.rx, out.ry);

            if (g_verbose && (frame % 60) == 0) {
                QueryPerformanceCounter(&t_now);
                double elapsed = (double)(t_now.QuadPart - t_start.QuadPart) / freq.QuadPart;
                const char* stats = g_demo_mode
                    ? (g_stats_device == 0 ? "A" : "B") : "AB";
                printf("[t=%.2f][%s][%s] dxA=%5ld dyA=%5ld dxB=%5ld dyB=%5ld | "
                       "lx=%+.3f ly=%+.3f rx=%+.3f ry=%+.3f\n",
                       elapsed, stats, mode_name(g_mode),
                       dxA, dyA, dxB, dyB,
                       out.lx, out.ly, out.rx, out.ry);
            }
        }

        frame++;
        Sleep(sleepMs);
    }

    /* Cleanup */
    printf("\nShutting down...\n");
    SetConsoleMode(hStdin, oldMode);
    vigem_shutdown();
    if (g_use_interception) {
        mice_stop_interception();
    } else {
        mice_stop_all();
    }
    printf("Goodbye.\n");
    return 0;
}
