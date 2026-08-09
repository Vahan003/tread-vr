/*
 * mouse_input.c — Per-device RawInput reader for multiple mice
 *
 * Strategy:
 *   1. Enumerate all mouse-class RawInput devices via GetRawInputDeviceList.
 *   2. For each mouse, spawn a dedicated thread that creates a hidden window,
 *      registers for RawInput with RIDEV_INPUTSINK, and pumps WM_INPUT.
 *   3. Each thread accumulates dx/dy via InterlockedExchangeAdd.
 *      Main loop reads via InterlockedExchange (snapshot + reset, no locks).
 *
 * Why a window per thread? RawInput delivers events via WM_INPUT, which
 * requires a message loop. RIDEV_INPUTSINK lets us receive input even
 * when our window is not focused, so the daemon can run in the background.
 */
#include "mouse_input.h"
#include "config.h"
#include <stdio.h>
#include <initguid.h>
#include <hidsdi.h>
#include <setupapi.h>

#pragma comment(lib, "hid.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "setupapi.lib")

MouseState g_mice[MAX_MICE];
int g_mouseCount = 0;
int g_device_a_index = -1;
int g_device_b_index = -1;

/* ---- Device enumeration ---- */

/* Extract VID/PID from a RawInput device name (contains HID registry path).
 * Returns 1 on success, 0 on failure. */
static int parse_vid_pid(const WCHAR* name, uint32_t* vid, uint32_t* pid) {
    /* Look for "VID_xxxx&PID_xxxx" pattern */
    const WCHAR* p = name;
    while (*p) {
        if (!_wcsnicmp(p, L"vid_", 4)) {
            *vid = (uint32_t)wcstoul(p + 4, NULL, 16);
        } else if (!_wcsnicmp(p, L"pid_", 4)) {
            *pid = (uint32_t)wcstoul(p + 4, NULL, 16);
        }
        p++;
    }
    return (*vid || *pid);
}

/* Fallback: try to get the Device Manager description via SetupAPI.
 * This gets the same string shown under "Mice and other pointing devices"
 * in Device Manager. Returns 1 on success, 0 on failure. */
static int get_setupapi_name(const WCHAR* hidPath, char* out, size_t outSize) {
    HDEVINFO devInfo = SetupDiGetClassDevsW(NULL, NULL, NULL,
        DIGCF_ALLCLASSES | DIGCF_DEVICEINTERFACE);
    if (devInfo == INVALID_HANDLE_VALUE) return 0;

    SP_DEVINFO_DATA devData;
    devData.cbSize = sizeof(devData);
    int found = 0;

    for (DWORD i = 0; SetupDiEnumDeviceInfo(devInfo, i, &devData); i++) {
        WCHAR buf[512] = {0};
        /* SPDRP_DEVICEDESC returns the device description shown in Device Manager */
        if (!SetupDiGetDeviceRegistryPropertyW(devInfo, &devData, SPDRP_DEVICEDESC,
                NULL, (PBYTE)buf, sizeof(buf) - sizeof(WCHAR), NULL)) {
            continue;
        }
        /* Match this device to our HID path by checking device instance ID */
        WCHAR instanceId[512] = {0};
        if (SetupDiGetDeviceInstanceIdW(devInfo, &devData, instanceId,
                sizeof(instanceId) / sizeof(WCHAR), NULL)) {
            /* If the instance ID is a substring match against our HID path,
             * treat as a match. HID paths use \\?\hid# VID_... PID_... while
             * instance IDs use HID\VID_... PID_... so we do a case-insensitive
             * substring check on the VID/PID portion. */
            if (wcsstr(hidPath, instanceId) || wcsstr(instanceId, hidPath)) {
                WideCharToMultiByte(CP_UTF8, 0, buf, -1, out, (int)outSize, NULL, NULL);
                found = 1;
                break;
            }
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    return found;
}

int mice_enumerate(void) {
    UINT nDevices = 0;
    UINT result = GetRawInputDeviceList(NULL, &nDevices, sizeof(RAWINPUTDEVICELIST));
    if (result == (UINT)-1 || nDevices == 0) {
        fprintf(stderr, "[mouse] GetRawInputDeviceList failed: %lu\n", GetLastError());
        return 0;
    }

    RAWINPUTDEVICELIST* list = (RAWINPUTDEVICELIST*)malloc(
        nDevices * sizeof(RAWINPUTDEVICELIST));
    if (!list) return 0;

    GetRawInputDeviceList(list, &nDevices, sizeof(RAWINPUTDEVICELIST));

    int found = 0;
    for (UINT i = 0; i < nDevices && found < MAX_MICE; i++) {
        if (list[i].dwType != RIM_TYPEMOUSE) continue;

        HANDLE hDev = list[i].hDevice;
        if (!hDev) continue;  /* Generic mouse, skip */

        /* Get device name (HID path) */
        UINT nameLen = 0;
        GetRawInputDeviceInfoW(hDev, RIDI_DEVICENAME, NULL, &nameLen);
        if (nameLen == 0) continue;
        WCHAR* name = (WCHAR*)malloc(nameLen * sizeof(WCHAR));
        if (!name) continue;
        GetRawInputDeviceInfoW(hDev, RIDI_DEVICENAME, name, &nameLen);

        /* Parse VID/PID from HID path */
        char productName[256] = {0};
        char hidPathUtf8[512] = {0};
        uint32_t vid = 0, pid = 0;
        parse_vid_pid(name, &vid, &pid);
        WideCharToMultiByte(CP_UTF8, 0, name, -1,
                            hidPathUtf8, sizeof(hidPathUtf8), NULL, NULL);

        /* Try (1): HidD_GetProductString — preferred, gives USB device's
         * embedded product string */
        HANDLE hHid = CreateFileW(name, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  NULL, OPEN_EXISTING, 0, NULL);
        if (hHid != INVALID_HANDLE_VALUE) {
            WCHAR product[128] = {0};
            if (HidD_GetProductString(hHid, product, sizeof(product))) {
                WideCharToMultiByte(CP_UTF8, 0, product, -1,
                                    productName, sizeof(productName), NULL, NULL);
            }
            CloseHandle(hHid);
        }

        /* Try (2): SetupAPI SPDRP_DEVICEDESC — Device Manager name
         * (works for devices without USB product strings, e.g., touchpads,
         *  generic HID-compliant mice, combo receivers) */
        if (productName[0] == 0) {
            get_setupapi_name(name, productName, sizeof(productName));
        }

        /* Try (3): Last resort — VID/PID string */
        if (productName[0] == 0) {
            snprintf(productName, sizeof(productName),
                     "Mouse VID_%04X PID_%04X", vid, pid);
        }

        MouseState* m = &g_mice[found];
        memset(m, 0, sizeof(*m));
        m->hDevice = hDev;
        m->vid = vid;
        m->pid = pid;
        strncpy(m->deviceName, productName, sizeof(m->deviceName) - 1);
        strncpy(m->hidPath, hidPathUtf8, sizeof(m->hidPath) - 1);

        /* Convert HID path to HidHide instance ID format.
         * Input:  \\?\HID#VID_045E&PID_028E#6&2c3b4d5e&0&0000#{guid}
         * Output: HID\VID_045E&PID_028E\6&2c3b4d5e&0&0000
         * Steps: skip prefix, replace # with \, strip the #{guid} suffix. */
        {
            const char* src = hidPathUtf8;
            /* Skip \\?\ prefix if present */
            if (strncmp(src, "\\\\?\\", 4) == 0) src += 4;
            /* Copy, replacing # with \, stopping at #{ (the GUID part) */
            size_t i = 0;
            while (src[i] && i < sizeof(m->instanceId) - 1) {
                if (src[i] == '#' && src[i+1] == '{') break;  /* start of GUID */
                m->instanceId[i] = (src[i] == '#') ? '\\' : src[i];
                i++;
            }
            m->instanceId[i] = 0;
        }

        m->dx = 0;
        m->dy = 0;

        printf("  [%d] %s  (VID_%04X PID_%04X)\n", found, m->deviceName, vid, pid);

        found++;
        free(name);
    }

    free(list);
    g_mouseCount = found;
    return found;
}

const char* mice_get_instance_id(int index) {
    if (index < 0 || index >= g_mouseCount) return NULL;
    return g_mice[index].instanceId;
}

/* ---- Single message pump thread for ALL mice ----
 *
 * Why ONE thread, not one per mouse:
 *   RegisterRawInputDevices is GLOBAL per process for a given usage page/usage.
 *   Calling it from multiple threads for the same mouse class causes the
 *   second call to REPLACE the first — only the last-registered window
 *   receives WM_INPUT messages. This produced a bug where one mouse's
 *   deltas silently failed to accumulate in demo mode.
 *
 * Solution: one thread, one window, one registration. Route events to
 * the correct g_mice[i] by hDevice lookup. InterlockedExchangeAdd is
 * still lock-free, so the main loop's snapshot semantics are unchanged.
 */

static HWND g_msg_hwnd = NULL;
static volatile int g_pump_running = 0;
static HANDLE g_pump_thread = NULL;
static DWORD g_pump_thread_id = 0;

static LRESULT CALLBACK msg_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI mouse_pump_thread(LPVOID param) {
    (void)param;

    /* Register a single hidden message-only window */
    WNDCLASSW wc = {0};
    wc.lpfnWndProc   = msg_wnd_proc;
    wc.lpszClassName = L"TreadVR_RawInputPump";
    wc.hInstance     = GetModuleHandleW(NULL);
    RegisterClassW(&wc);

    g_msg_hwnd = CreateWindowExW(0, L"TreadVR_RawInputPump", L"TreadVR", 0,
                                 0, 0, 0, 0, HWND_MESSAGE, NULL,
                                 GetModuleHandleW(NULL), NULL);
    if (!g_msg_hwnd) {
        fprintf(stderr, "[mouse] CreateWindow failed: %lu\n", GetLastError());
        return 1;
    }

    /* Single RawInput registration for the mouse class.
     * RIDEV_INPUTSINK keeps events flowing even when window is not focused. */
    RAWINPUTDEVICE rid;
    rid.usUsagePage = 0x01;  /* Generic Desktop */
    rid.usUsage     = 0x02;  /* Mouse */
    rid.dwFlags     = RIDEV_INPUTSINK;
    rid.hwndTarget  = g_msg_hwnd;

    if (!RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
        fprintf(stderr, "[mouse] RegisterRawInputDevices failed: %lu\n",
                GetLastError());
        DestroyWindow(g_msg_hwnd);
        g_msg_hwnd = NULL;
        return 1;
    }

    g_pump_running = 1;

    MSG msg;
    while (g_pump_running) {
        /* PeekMessage so we can periodically check g_pump_running */
        while (PeekMessageW(&msg, g_msg_hwnd, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_INPUT) {
                /* Use stack buffer instead of malloc — at high mouse polling
                 * rates (1000Hz+), malloc/free per event causes heap contention
                 * and "clanky" throttling at high tread speeds. RAWINPUT is
                 * at most ~48 bytes, so this is safe on the stack. */
                BYTE stackBuf[256];
                UINT dwSize = sizeof(stackBuf);
                
                if (GetRawInputData((HRAWINPUT)msg.lParam, RID_INPUT,
                                    stackBuf, &dwSize,
                                    sizeof(RAWINPUTHEADER)) == dwSize) {
                    RAWINPUT* raw = (RAWINPUT*)stackBuf;
                    if (raw->header.dwType == RIM_TYPEMOUSE) {
                        /* Route to the correct MouseState by hDevice. */
                        for (int i = 0; i < g_mouseCount; i++) {
                            if (raw->header.hDevice == g_mice[i].hDevice) {
                                if ((raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0) {
                                    InterlockedExchangeAdd(&g_mice[i].dx,
                                                           raw->data.mouse.lLastX);
                                    InterlockedExchangeAdd(&g_mice[i].dy,
                                                           raw->data.mouse.lLastY);
                                }
                                break;
                            }
                        }
                    }
                }
            } else {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }

        Sleep(1);  /* Yield CPU; we're idle 99% of the time */
    }

    /* Unregister */
    RAWINPUTDEVICE rid_off;
    rid_off.usUsagePage = 0x01;
    rid_off.usUsage     = 0x02;
    rid_off.dwFlags     = RIDEV_REMOVE;
    rid_off.hwndTarget  = NULL;
    RegisterRawInputDevices(&rid_off, 1, sizeof(rid_off));

    DestroyWindow(g_msg_hwnd);
    g_msg_hwnd = NULL;
    UnregisterClassW(L"TreadVR_RawInputPump", GetModuleHandleW(NULL));
    return 0;
}

int mice_start_all(void) {
    /* Start ONE pump thread for all mice.
     * Each g_mice[i].running is set to 1 to indicate "this device is being
     * polled" — the pump thread reads ALL enumerated mice, but main.c only
     * snapshots the ones the user selected. */
    for (int i = 0; i < g_mouseCount; i++) {
        g_mice[i].running = 1;
        g_mice[i].thread = NULL;  /* no per-mouse thread anymore */
        g_mice[i].threadId = 0;
    }

    g_pump_thread = CreateThread(NULL, 0, mouse_pump_thread,
                                 NULL, 0, &g_pump_thread_id);
    if (!g_pump_thread) {
        fprintf(stderr, "[mouse] Failed to start pump thread: %lu\n",
                GetLastError());
        return 1;
    }

    /* Give the pump thread time to register */
    Sleep(150);
    if (!g_pump_running) {
        fprintf(stderr, "[mouse] Pump thread failed to start\n");
        return 1;
    }

    printf("[mouse] pump thread started, polling %d device(s)\n", g_mouseCount);
    return 0;
}

void mice_stop_all(void) {
    /* Stop the single pump thread */
    g_pump_running = 0;
    if (g_pump_thread) {
        WaitForSingleObject(g_pump_thread, 1000);
        CloseHandle(g_pump_thread);
        g_pump_thread = NULL;
    }

    /* Mark all mice as not running */
    for (int i = 0; i < g_mouseCount; i++) {
        g_mice[i].running = 0;
    }
    printf("[mouse] pump thread stopped\n");
}

/* ============================================================
 * Interception driver support (optional, runtime DLL loading)
 *
 * Interception is a kernel-mode filter driver that sits BELOW
 * mouclass.sys. When TreadVR blocks a tread mouse event, it never
 * reaches the Windows cursor, RawInput, DirectInput, or any game.
 *
 * The DLL is loaded dynamically — no compile-time or link-time
 * dependency. If interception.dll is not present, TreadVR falls
 * back to RawInput mode.
 * ============================================================ */

/* Interception types — must match the actual Interception API.
 * Based on the official interception.h from oblitum/Interception. */

typedef void* InterceptionContext;
typedef int InterceptionDevice;
typedef int InterceptionFilter;

/* Mouse stroke structure. Must match InterceptionMouseStroke exactly.
 * Layout: state(2) flags(2) rolling(2) pad(2) x(4) y(4) info(4) = 20 bytes */
typedef struct {
    unsigned short state;
    unsigned short flags;
    short rolling;
    int x;
    int y;
    unsigned int information;
} IcptMouseStroke;

/* Filter constants */
#define ICP_FILTER_MOUSE_MOVE  0x4000
#define ICP_FILTER_MOUSE_ALL   0xFFFF

/* Mouse flags — from Interception API:
 * INTERCEPTION_MOUSE_MOVE_RELATIVE = 0x0000 (default, no flag set)
 * INTERCEPTION_MOUSE_MOVE_ABSOLUTE = 0x0001
 * So "relative" means the ABSOLUTE bit is NOT set. */
#define ICP_MOUSE_MOVE_ABSOLUTE 0x0001

/* Device range: keyboards 1-10, mice 11-20 */
#define ICP_IS_MOUSE(dev) ((dev) >= 11 && (dev) <= 20)

/* Function pointer types */
typedef InterceptionContext (*IcptCreateContext)(void);
typedef void (*IcptDestroyContext)(InterceptionContext);
typedef void (*IcptSetFilter)(InterceptionContext, int(*)(InterceptionDevice), InterceptionFilter);
typedef InterceptionDevice (*IcptWait)(InterceptionContext);
typedef int (*IcptReceive)(InterceptionContext, InterceptionDevice, void*, unsigned int);
typedef int (*IcptSend)(InterceptionContext, InterceptionDevice, const void*, unsigned int);
typedef int (*IcptGetHwId)(InterceptionContext, InterceptionDevice, void*, unsigned int);
typedef int (*IcptIsMouse)(InterceptionDevice);

/* Function pointers — loaded at runtime */
static HMODULE g_icpt_dll = NULL;
static IcptCreateContext  p_create_context = NULL;
static IcptDestroyContext p_destroy_context = NULL;
static IcptSetFilter      p_set_filter = NULL;
static IcptWait           p_wait = NULL;
static IcptReceive        p_receive = NULL;
static IcptSend           p_send = NULL;
static IcptGetHwId        p_get_hwid = NULL;
static IcptIsMouse        p_is_mouse = NULL;

/* Predicate function passed to interception_set_filter */
static int icpt_is_mouse_pred(InterceptionDevice dev) {
    return ICP_IS_MOUSE(dev);
}

/* Pump thread state */
static InterceptionContext g_icpt_ctx = NULL;
static volatile int g_icpt_running = 0;
static HANDLE g_icpt_thread = NULL;

/* Case-insensitive substring search */
static const char* icpt_stristr(const char* haystack, const char* needle) {
    if (!haystack || !needle || !*needle) return haystack;
    size_t nl = strlen(needle);
    for (const char* p = haystack; *p; p++) {
        if (_strnicmp(p, needle, nl) == 0) return p;
    }
    return NULL;
}

/* Device-number mapping table — maps Interception device numbers to g_mice[]
 * indices. Interception assigns unique numbers 1-20 to each physical mouse.
 * We learn the mapping on first event: the first device that matches a
 * selected device's VID/PID claims that g_mice[] index. Once claimed,
 * no other device number can claim the same index. This fixes the bug where
 * two physical mice with the same VID/PID both get captured — only the one
 * that sends events first (and matches a selected device) gets captured. */
#define MAX_ICPT_DEVICES 20
static int g_icpt_dev_map[MAX_ICPT_DEVICES + 1];  /* [0] unused, [1..20] = device numbers */
static int g_icpt_dev_map_init = 0;

/* Match an Interception hardware ID against SELECTED tread mice only.
 * Uses device-number mapping to handle duplicate VID/PID correctly:
 * each g_mice[] index can only be claimed by ONE Interception device number.
 * Returns the g_mice[] index, or -1 if no match (forward to system). */
static int icpt_match_device(int device_num, const char* hwid) {
    /* Initialize mapping table on first call */
    if (!g_icpt_dev_map_init) {
        for (int i = 0; i <= MAX_ICPT_DEVICES; i++) g_icpt_dev_map[i] = -1;
        g_icpt_dev_map_init = 1;
    }

    /* If this device number is already mapped, use the stored index */
    if (device_num >= 1 && device_num <= MAX_ICPT_DEVICES) {
        if (g_icpt_dev_map[device_num] >= 0) {
            return g_icpt_dev_map[device_num];
        }
    }

    /* Not yet mapped — try to match by VID/PID against SELECTED devices */
    if (!hwid || !hwid[0]) return -1;

    int selected[2] = { g_device_a_index, g_device_b_index };
    for (int s = 0; s < 2; s++) {
        int i = selected[s];
        if (i < 0 || i >= g_mouseCount) continue;

        char vidPid[32];
        snprintf(vidPid, sizeof(vidPid), "VID_%04X&PID_%04X",
                 g_mice[i].vid, g_mice[i].pid);
        if (icpt_stristr(hwid, vidPid)) {
            /* Check if this g_mice[] index is already claimed by a
             * different Interception device number. If so, this is a
             * DIFFERENT physical device with the same VID/PID — the
             * gaming mouse. Don't capture it; let it pass through. */
            int already_claimed = 0;
            for (int d = 1; d <= MAX_ICPT_DEVICES; d++) {
                if (g_icpt_dev_map[d] == i) {
                    already_claimed = 1;
                    break;
                }
            }
            if (!already_claimed) {
                /* Claim this device number for this g_mice[] index */
                if (device_num >= 1 && device_num <= MAX_ICPT_DEVICES) {
                    g_icpt_dev_map[device_num] = i;
                }
                return i;
            }
            /* Already claimed — this is a different physical device.
             * Continue checking other selected devices (might match B). */
        }
    }
    return -1;
}

/* Load interception.dll and resolve function pointers.
 * Returns 0 on success, -1 if DLL not found or functions missing. */
static int icpt_load_dll(void) {
    if (g_icpt_dll) return 0;  /* already loaded */

    /* Try loading from the exe's directory first (robust against
     * working directory changes when running as admin) */
    char exePath[MAX_PATH];
    char dllPath[MAX_PATH];
    GetModuleFileNameA(NULL, exePath, MAX_PATH);
    
    char* lastSlash = strrchr(exePath, '\\');
    if (lastSlash) {
        strcpy_s(dllPath, MAX_PATH, exePath);
        lastSlash = strrchr(dllPath, '\\');
        if (lastSlash) {
            lastSlash[1] = 0;
            strcat_s(dllPath, MAX_PATH, "interception.dll");
            g_icpt_dll = LoadLibraryA(dllPath);
        }
    }

    /* Fallback: search system paths */
    if (!g_icpt_dll) {
        g_icpt_dll = LoadLibraryA("interception.dll");
    }

    if (!g_icpt_dll) {
        return -1;
    }

    p_create_context  = (IcptCreateContext) GetProcAddress(g_icpt_dll, "interception_create_context");
    p_destroy_context = (IcptDestroyContext)GetProcAddress(g_icpt_dll, "interception_destroy_context");
    p_set_filter      = (IcptSetFilter)     GetProcAddress(g_icpt_dll, "interception_set_filter");
    p_wait            = (IcptWait)          GetProcAddress(g_icpt_dll, "interception_wait");
    p_receive         = (IcptReceive)       GetProcAddress(g_icpt_dll, "interception_receive");
    p_send            = (IcptSend)          GetProcAddress(g_icpt_dll, "interception_send");
    p_get_hwid        = (IcptGetHwId)       GetProcAddress(g_icpt_dll, "interception_get_hardware_id");
    p_is_mouse        = (IcptIsMouse)       GetProcAddress(g_icpt_dll, "interception_is_mouse");

    if (!p_create_context || !p_destroy_context || !p_set_filter ||
        !p_wait || !p_receive || !p_send || !p_get_hwid || !p_is_mouse) {
        fprintf(stderr, "[interception] DLL loaded but missing functions\n");
        FreeLibrary(g_icpt_dll);
        g_icpt_dll = NULL;
        return -1;
    }
    return 0;
}

int mice_is_interception_available(void) {
    if (icpt_load_dll() != 0) return 0;
    return 1;
}

/* Interception pump thread.
 * Receives mouse events, matches by VID/PID against g_mice[].
 * Tread mice events are captured (NOT forwarded) — their dx/dy
 * accumulates into g_mice[].dx/dy just like the RawInput pump.
 * All other mice pass through to the system unchanged. */
static DWORD WINAPI icpt_pump_thread(LPVOID param) {
    (void)param;

    g_icpt_ctx = p_create_context();
    if (!g_icpt_ctx) {
        fprintf(stderr, "[interception] Failed to create context\n");
        return 1;
    }

    /* Filter: intercept all mouse movement events */
    p_set_filter(g_icpt_ctx, icpt_is_mouse_pred, ICP_FILTER_MOUSE_ALL);

    g_icpt_running = 1;
    printf("[interception] Pump thread started — filtering all mouse events\n");
    printf("[interception] Tread mice (by VID/PID) will be captured, others pass through\n");

    InterceptionDevice device;
    IcptMouseStroke stroke;

    while (g_icpt_running) {
        /* interception_wait blocks until an event arrives */
        device = p_wait(g_icpt_ctx);
        if (!g_icpt_running) break;  /* shutting down */
        if (device == 0) continue;   /* error or spurious wake */

        int n = p_receive(g_icpt_ctx, device, &stroke, 1);
        if (n <= 0) continue;

        /* Only process mouse devices */
        if (!ICP_IS_MOUSE(device)) {
            /* Not a mouse — forward unchanged */
            p_send(g_icpt_ctx, device, &stroke, 1);
            continue;
        }

        /* Fast path: check the cached device-number mapping first.
         * After calibration, we know which Interception device number
         * maps to which g_mice[] index. This avoids calling
         * interception_get_hardware_id (kernel call) + WideCharToMultiByte
         * + string search on EVERY event — at 1000+ events/sec, those
         * operations cause the "clanky" throttling at high tread speeds. */
        int mouse_idx = -1;
        if (device >= 1 && device <= MAX_ICPT_DEVICES && g_icpt_dev_map_init) {
            mouse_idx = g_icpt_dev_map[device];
        }

        /* Slow path: only for unmapped devices (before/during calibration) */
        if (mouse_idx < 0 && g_icpt_dev_map_init) {
            /* Get hardware ID to identify the physical device.
             * interception_get_hardware_id returns a WIDE string (wchar_t),
             * not a narrow char string. We must read it as wide and convert. */
            wchar_t hwidWide[500] = {0};
            p_get_hwid(g_icpt_ctx, device, hwidWide, sizeof(hwidWide) - sizeof(wchar_t));
            char hwid[500] = {0};
            WideCharToMultiByte(CP_UTF8, 0, hwidWide, -1, hwid, sizeof(hwid) - 1, NULL, NULL);

            /* Match against our selected tread mice */
            mouse_idx = icpt_match_device(device, hwid);
        }

        if (mouse_idx >= 0) {
            /* This is a tread mouse — capture the deltas, DON'T forward.
             * The event is swallowed: no cursor movement, no RawInput,
             * no DirectInput, no game sees it. */
            /* Relative movement = ABSOLUTE bit NOT set */
            if (!(stroke.flags & ICP_MOUSE_MOVE_ABSOLUTE)) {
                InterlockedExchangeAdd(&g_mice[mouse_idx].dx, stroke.x);
                InterlockedExchangeAdd(&g_mice[mouse_idx].dy, stroke.y);
            }
            /* Don't call p_send — event is blocked */
        } else {
            /* Not a tread mouse — forward to system (cursor moves normally) */
            p_send(g_icpt_ctx, device, &stroke, 1);
        }
    }

    if (g_icpt_ctx) {
        p_destroy_context(g_icpt_ctx);
        g_icpt_ctx = NULL;
    }
    printf("[interception] Pump thread stopped\n");
    return 0;
}

int mice_start_interception(void) {
    if (icpt_load_dll() != 0) {
        fprintf(stderr, "[interception] interception.dll not found.\n");
        fprintf(stderr, "[interception] Run install_interception.bat to install.\n");
        fprintf(stderr, "[interception] Falling back to RawInput mode.\n");
        return 1;
    }

    g_icpt_thread = CreateThread(NULL, 0, icpt_pump_thread,
                                  NULL, 0, NULL);
    if (!g_icpt_thread) {
        fprintf(stderr, "[interception] Failed to start pump thread: %lu\n",
                GetLastError());
        return 1;
    }

    /* Give the pump thread time to start and create the context */
    Sleep(200);
    if (!g_icpt_running) {
        fprintf(stderr, "[interception] Pump thread failed to start\n");
        return 1;
    }

    /* ---- Calibration phase ----
     * Ask user to wiggle each selected device so we learn the Interception
     * device number mapping. This is necessary when multiple mice have the
     * same VID/PID — the auto-assign can't distinguish them, so we let the
     * user explicitly identify which physical mouse is Device A and B. */
    printf("\n[interception] === Calibration ===\n");

    /* Initialize mapping table */
    for (int i = 0; i <= MAX_ICPT_DEVICES; i++) g_icpt_dev_map[i] = -1;
    g_icpt_dev_map_init = 1;

    /* Calibrate Device A */
    if (g_device_a_index >= 0) {
        printf("[interception] Wiggle Device A (%s) now...\n",
               g_mice[g_device_a_index].deviceName);
        fflush(stdout);

        /* Wait for first mouse event — poll for up to 30 seconds */
        int cal_dev = -1;
        for (int t = 0; t < 3000 && g_icpt_running; t++) {
            /* Check if any device has been claimed for A */
            for (int d = 1; d <= MAX_ICPT_DEVICES; d++) {
                if (g_icpt_dev_map[d] == g_device_a_index) {
                    cal_dev = d;
                    break;
                }
            }
            if (cal_dev >= 0) break;
            Sleep(10);
        }
        if (cal_dev >= 0) {
            printf("[interception] Device A calibrated (Interception device #%d)\n", cal_dev);
        } else {
            printf("[interception] Device A calibration timeout — using auto-assign\n");
        }
    }

    /* Calibrate Device B (if selected and different from A) */
    if (g_device_b_index >= 0 && g_device_b_index != g_device_a_index) {
        printf("[interception] Wiggle Device B (%s) now...\n",
               g_mice[g_device_b_index].deviceName);
        fflush(stdout);

        int cal_dev = -1;
        for (int t = 0; t < 3000 && g_icpt_running; t++) {
            for (int d = 1; d <= MAX_ICPT_DEVICES; d++) {
                if (g_icpt_dev_map[d] == g_device_b_index) {
                    cal_dev = d;
                    break;
                }
            }
            if (cal_dev >= 0) break;
            Sleep(10);
        }
        if (cal_dev >= 0) {
            printf("[interception] Device B calibrated (Interception device #%d)\n", cal_dev);
        } else {
            printf("[interception] Device B calibration timeout — using auto-assign\n");
        }
    }

    printf("[interception] Calibration complete.\n\n");
    printf("[interception] Active — tread mice events will be captured at kernel level\n");
    return 0;
}

void mice_stop_interception(void) {
    g_icpt_running = 0;

    /* Destroy the context from the main thread — this causes
     * interception_wait to return, unblocking the pump thread. */
    if (g_icpt_ctx) {
        p_destroy_context(g_icpt_ctx);
        g_icpt_ctx = NULL;
    }

    if (g_icpt_thread) {
        WaitForSingleObject(g_icpt_thread, 2000);
        CloseHandle(g_icpt_thread);
        g_icpt_thread = NULL;
    }

    /* Reset device-number mapping table so re-learning starts fresh
     * when Interception is restarted (I key toggle) */
    g_icpt_dev_map_init = 0;

    /* Don't unload the DLL — it might be needed again if the user
     * restarts. The OS cleans it up on process exit. */
}

