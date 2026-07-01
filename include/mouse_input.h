/*
 * mouse_input.h — Per-device RawInput reader for multiple mice
 *
 * Windows by default merges all mice into one cursor. To get
 * independent streams from two physical mice we must register
 * for RawInput with RIDEV_INPUTSINK, which gives us a unique
 * hDevice per physical device in each WM_INPUT message.
 *
 * One thread per mouse. Each thread pumps its own message queue
 * and accumulates dx/dy using Win32 Interlocked functions.
 * The main loop snapshots via InterlockedExchange — no locks,
 * no waiting. We use Interlocked instead of <stdatomic.h> because
 * MSVC's C11 atomics support is flaky across versions (VS 2019
 * requires /std:c11, VS 2022 added /Zc:stdC11atomics, VS 17/18
 * Preview changed the rules again). Interlocked has worked on
 * every MSVC since VS 2005.
 *
 * Device labeling: "Device A" and "Device B" are the two selected
 * devices (formerly called Left/Right). The kinematics math is
 * identical — linear = (vA + vB) * 0.5, angular = (vB - vA) * 0.5.
 * The names are just labels; --left and --right flags remain for
 * backwards compatibility.
 */
#ifndef TREADVR_MOUSE_INPUT_H
#define TREADVR_MOUSE_INPUT_H

#include <windows.h>
#include <stdint.h>

#define MAX_MICE 8

typedef struct {
    HANDLE hDevice;             /* RawInput device handle (set during enumeration) */
    char   deviceName[256];     /* Human-readable name for logging */
    char   hidPath[512];        /* Full HID registry path (\\?\HID#...) */
    char   instanceId[512];     /* HidHide-format instance ID (HID\VID_...&PID_...\...) */
    uint32_t vid;               /* USB Vendor ID */
    uint32_t pid;               /* USB Product ID */

    /* Interlocked accumulators — read with InterlockedExchange in main loop.
     * Volatile LONG is the correct type for Interlocked* APIs. */
    volatile LONG dx;           /* Accumulated X delta since last snapshot */
    volatile LONG dy;           /* Accumulated Y delta since last snapshot */

    /* Thread state */
    HANDLE thread;
    DWORD  threadId;
    volatile int running;
} MouseState;

extern MouseState g_mice[MAX_MICE];
extern int g_mouseCount;        /* Total enumerated mice (up to MAX_MICE) */

/* Indices into g_mice[] for the two selected devices.
 * -1 means "not selected" (only valid for g_device_b_index in demo mode). */
extern int g_device_a_index;
extern int g_device_b_index;

/*
 * Enumerate ALL mouse-class RawInput devices (up to MAX_MICE).
 * Populates g_mice[]. Does NOT auto-assign A/B — caller picks indices.
 * Tries multiple name sources for each device:
 *   1. HidD_GetProductString (preferred)
 *   2. SetupDiGetDeviceRegistryProperty(SPDRP_DEVICEDESC) (fallback)
 *   3. VID/PID string from HID path (last resort)
 * Returns the number found.
 */
int mice_enumerate(void);

/*
 * Get the HID instance ID for a mouse at the given index.
 * Returns NULL if index is out of range.
 * The instance ID is in the format HidHide expects:
 *   HID\VID_xxxx&PID_xxxx\<instance>
 * Caller does NOT free — pointer into g_mice[i].hidPath.
 */
const char* mice_get_instance_id(int index);

/*
 * Start one RawInput-pumping thread per enumerated mouse.
 * Each thread runs until mouse_stop_all() is called.
 * Returns 0 on success, non-zero on failure.
 */
int mice_start_all(void);

/*
 * Signal all mouse threads to stop and wait for them to exit.
 */
void mice_stop_all(void);

/* ============================================================
 * Interception driver support (optional, runtime-loaded DLL)
 *
 * Interception is a kernel-mode filter driver that sits BELOW
 * mouclass.sys. When TreadVR blocks a tread mouse via Interception,
 * the event never reaches:
 *   - Windows cursor (mouclass.sys)
 *   - RawInput (WM_INPUT delivery)
 *   - DirectInput
 *   - Any game or application
 *
 * This is the ONLY reliable way to prevent games from seeing
 * tread mice while still reading them in TreadVR.
 *
 * Usage: run TreadVR with --interception flag as Administrator.
 * Requires interception.dll (from install_interception.bat).
 * ============================================================ */

/* Check if interception.dll is available (can be loaded). */
int mice_is_interception_available(void);

/* Start the Interception pump thread. Call AFTER mice_enumerate()
 * and device selection — the pump matches events by VID/PID against
 * the g_mice[] entries. Selected tread mice are captured (events
 * swallowed), all other mice pass through to the system.
 * Returns 0 on success. */
int mice_start_interception(void);

/* Stop the Interception pump thread and release the DLL. */
void mice_stop_interception(void);

/*
 * Snapshot-and-reset a single mouse's dx accumulator.
 * Atomically reads the current dx and sets it to 0 via InterlockedExchange.
 * Safe to call from the main loop at any frequency.
 * Returns 0 if m is NULL.
 */
static inline long mouse_snapshot_dx(MouseState* m) {
    if (!m) return 0;
    return InterlockedExchange(&m->dx, 0);
}

static inline long mouse_snapshot_dy(MouseState* m) {
    if (!m) return 0;
    return InterlockedExchange(&m->dy, 0);
}

#endif /* TREADVR_MOUSE_INPUT_H */
