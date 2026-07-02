/*
 * vigem_output.c — ViGEm virtual controller output
 *
 * Requires ViGEmBus driver installed: https://github.com/ViGEm/ViGEmBus/releases
 * Requires ViGEmClient C library:    https://github.com/ViGEm/ViGEmClient
 *
 * Supports Xbox 360, Xbox Series S/X, and DualShock 4 virtual controllers.
 * Stubs for Steam Controller and Generic DirectInput fall back to Xbox 360.
 *
 * The virtual controller appears in Windows joy.cpl the moment vigem_init()
 * succeeds. SteamVR enumerates it and exposes it in the binding UI.
 *
 * Idle threshold: when |linear| and |angular| are both below
 * TREAD_IDLE_THRESHOLD, we emit zero. This lets VR controllers take over
 * the same SteamVR action (sum semantics in legacy bindings) without
 * conflict.
 *
 * Axis mapping:
 *   Xbox 360 / Xbox Series: SHORT range [-32768, +32767], 0 = center
 *   DualShock 4: BYTE range [0, 255], 128 = center
 * The kinematics layer always outputs floats in [-1, +1]. This file
 * converts to the appropriate report format based on the device type.
 */
#include "vigem_output.h"
#include "config.h"

/* Windows.h MUST be included before ViGEm headers — they use USHORT, BYTE,
 * FORCEINLINE etc. without including windows.h themselves. Without this,
 * you get "syntax error: identifier 'USHORT'" cascading through ViGEmCommon.h.
 * WIN32_LEAN_AND_MEAN keeps the include lightweight but still defines the
 * types ViGEm needs. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <initguid.h>

#include <stdio.h>
#include <math.h>

/* ViGEmClient headers — actual filenames in the ViGEmClient source repo are
 * ViGEmClient.h, ViGEmCommon.h, ViGEmUtil.h (NOT Client.h/Target.h/Util.h).
 * ViGEmClient.h is the master include and pulls in the other two. */
#include <ViGEm/ViGEmClient.h>

/* VID/PID for each device type */
#define XBOX360_VID        0x045E
#define XBOX360_PID        0x028E
#define XBOX_SERIES_VID    0x045E
#define XBOX_SERIES_PID    0x0B00
#define DS4_VID            0x054C
#define DS4_PID            0x09CC

static PVIGEM_CLIENT g_client = NULL;
static PVIGEM_TARGET g_target = NULL;
static VirtualDeviceType g_dev_type = VDEV_XBOX360;

/* Xbox report (XUSB_REPORT is defined in ViGEmCommon.h) */
static XUSB_REPORT g_xusb_report;

/* DS4 report (DS4_REPORT is defined in ViGEmCommon.h) */
static DS4_REPORT g_ds4_report;

/* ---- Device type helpers ---- */

const char* vdev_name(VirtualDeviceType type) {
    switch (type) {
        case VDEV_XBOX360:     return "Xbox 360 Controller";
        case VDEV_XBOX_SERIES: return "Xbox Series S/X Controller";
        case VDEV_DS4:         return "DualShock 4 Controller";
        case VDEV_STEAM:       return "Steam Controller (stub - falls back to Xbox 360)";
        case VDEV_GENERIC:     return "Generic DirectInput (stub - falls back to Xbox 360)";
        default:               return "Unknown";
    }
}

const char* vdev_flag_name(VirtualDeviceType type) {
    switch (type) {
        case VDEV_XBOX360:     return "xbox360";
        case VDEV_XBOX_SERIES: return "xbox_series";
        case VDEV_DS4:         return "ds4";
        case VDEV_STEAM:       return "steam";
        case VDEV_GENERIC:     return "generic";
        default:               return "unknown";
    }
}

int vdev_parse(const char* name) {
    if (!name) return -1;
    if (!_stricmp(name, "xbox360"))      return VDEV_XBOX360;
    if (!_stricmp(name, "xbox"))         return VDEV_XBOX360;  /* alias */
    if (!_stricmp(name, "xbox_series"))  return VDEV_XBOX_SERIES;
    if (!_stricmp(name, "ds4"))          return VDEV_DS4;
    if (!_stricmp(name, "dualshock4"))   return VDEV_DS4;      /* alias */
    if (!_stricmp(name, "steam"))        return VDEV_STEAM;
    if (!_stricmp(name, "generic"))      return VDEV_GENERIC;
    return -1;
}

/* ---- Axis converters ---- */

/* Convert float [-1, +1] to Xbox SHORT [-32767, +32767] (0 = center) */
static SHORT float_to_xbox(float v) {
    return (SHORT)(v * 32767.0f);
}

/* Convert float [-1, +1] to DS4 BYTE [0, 255] (128 = center) */
static unsigned char float_to_ds4(float v) {
    return (unsigned char)((v + 1.0f) * 127.5f);
}

/* ---- Initialization ---- */

int vigem_init(VirtualDeviceType device_type) {
    /* Stubs fall back to Xbox 360 */
    VirtualDeviceType actual_type = device_type;
    if (actual_type == VDEV_STEAM || actual_type == VDEV_GENERIC) {
        printf("[vigem] %s not yet implemented, falling back to Xbox 360.\n",
               vdev_name(device_type));
        actual_type = VDEV_XBOX360;
    }

    g_dev_type = actual_type;

    g_client = vigem_alloc();
    if (!g_client) {
        fprintf(stderr, "[vigem] vigem_alloc failed\n");
        return 1;
    }

    VIGEM_ERROR status = vigem_connect(g_client);
    if (!VIGEM_SUCCESS(status)) {
        fprintf(stderr, "[vigem] vigem_connect failed: 0x%X\n", status);
        fprintf(stderr, "[vigem] Is ViGEmBus driver installed?\n");
        fprintf(stderr, "[vigem]   https://github.com/ViGEm/ViGEmBus/releases\n");
        vigem_free(g_client);
        g_client = NULL;
        return 1;
    }

    if (actual_type == VDEV_DS4) {
        /* ---- DualShock 4 ---- */
        g_target = vigem_target_ds4_alloc();
        if (!g_target) {
            fprintf(stderr, "[vigem] vigem_target_ds4_alloc failed\n");
            vigem_disconnect(g_client);
            vigem_free(g_client);
            g_client = NULL;
            return 1;
        }

        vigem_target_set_vid(g_target, DS4_VID);
        vigem_target_set_pid(g_target, DS4_PID);

        status = vigem_target_add(g_client, g_target);
        if (!VIGEM_SUCCESS(status)) {
            fprintf(stderr, "[vigem] vigem_target_add (DS4) failed: 0x%X\n", status);
            vigem_target_free(g_target);
            vigem_disconnect(g_client);
            vigem_free(g_client);
            g_target = NULL;
            g_client = NULL;
            return 1;
        }

        /* Initialize DS4 report to center (128 = neutral) */
        memset(&g_ds4_report, 0, sizeof(g_ds4_report));
        g_ds4_report.bThumbLX = 128;
        g_ds4_report.bThumbLY = 128;
        g_ds4_report.bThumbRX = 128;
        g_ds4_report.bThumbRY = 128;

        printf("[vigem] Virtual DualShock 4 controller created\n");
    } else {
        /* ---- Xbox 360 or Xbox Series (both use XUSB_REPORT) ---- */
        g_target = vigem_target_x360_alloc();
        if (!g_target) {
            fprintf(stderr, "[vigem] vigem_target_x360_alloc failed\n");
            vigem_disconnect(g_client);
            vigem_free(g_client);
            g_client = NULL;
            return 1;
        }

        if (actual_type == VDEV_XBOX_SERIES) {
            vigem_target_set_vid(g_target, XBOX_SERIES_VID);
            vigem_target_set_pid(g_target, XBOX_SERIES_PID);
        } else {
            vigem_target_set_vid(g_target, XBOX360_VID);
            vigem_target_set_pid(g_target, XBOX360_PID);
        }

        status = vigem_target_add(g_client, g_target);
        if (!VIGEM_SUCCESS(status)) {
            fprintf(stderr, "[vigem] vigem_target_add failed: 0x%X\n", status);
            vigem_target_free(g_target);
            vigem_disconnect(g_client);
            vigem_free(g_client);
            g_target = NULL;
            g_client = NULL;
            return 1;
        }

        XUSB_REPORT_INIT(&g_xusb_report);

        const char* dev_name = (actual_type == VDEV_XBOX_SERIES)
                             ? "Xbox Series S/X" : "Xbox 360";
        printf("[vigem] Virtual %s controller created\n", dev_name);
    }

    printf("[vigem] Open joy.cpl to verify it appears\n");
    return 0;
}

/* ---- Output ---- */

void vigem_emit(float linear, float angular) {
    /* Delegate to vigem_emit_axes with lx=0, ry=0 */
    vigem_emit_axes(0.0f, linear, angular, 0.0f);
}

void vigem_emit_axes(float lx, float ly, float rx, float ry) {
    if (!g_client || !g_target) return;

    /* Clamp all four axes */
    if (lx >  1.0f) lx =  1.0f;
    if (lx < -1.0f) lx = -1.0f;
    if (ly >  1.0f) ly =  1.0f;
    if (ly < -1.0f) ly = -1.0f;
    if (rx >  1.0f) rx =  1.0f;
    if (rx < -1.0f) rx = -1.0f;
    if (ry >  1.0f) ry =  1.0f;
    if (ry < -1.0f) ry = -1.0f;

    /* Idle threshold per-axis: when treads are still, emit zero so VR
     * controllers bound to the same action can drive the game. */
    if (fabsf(lx) < TREAD_IDLE_THRESHOLD) lx = 0.0f;
    if (fabsf(ly) < TREAD_IDLE_THRESHOLD) ly = 0.0f;
    if (fabsf(rx) < TREAD_IDLE_THRESHOLD) rx = 0.0f;
    if (fabsf(ry) < TREAD_IDLE_THRESHOLD) ry = 0.0f;

    if (g_dev_type == VDEV_DS4) {
        /* DualShock 4: BYTE range [0, 255], 128 = center */
        g_ds4_report.bThumbLX = float_to_ds4(lx);
        g_ds4_report.bThumbLY = float_to_ds4(ly);
        g_ds4_report.bThumbRX = float_to_ds4(rx);
        g_ds4_report.bThumbRY = float_to_ds4(ry);

        vigem_target_ds4_update(g_client, g_target, g_ds4_report);
    } else {
        /* Xbox 360 / Xbox Series: SHORT range [-32768, +32767], 0 = center */
        g_xusb_report.sThumbLX = float_to_xbox(lx);
        g_xusb_report.sThumbLY = float_to_xbox(ly);
        g_xusb_report.sThumbRX = float_to_xbox(rx);
        g_xusb_report.sThumbRY = float_to_xbox(ry);

        vigem_target_x360_update(g_client, g_target, g_xusb_report);
    }
}

/* ---- Shutdown ---- */

void vigem_shutdown(void) {
    if (g_target && g_client) {
        /* Zero out sticks before removal */
        if (g_dev_type == VDEV_DS4) {
            memset(&g_ds4_report, 0, sizeof(g_ds4_report));
            g_ds4_report.bThumbLX = 128;
            g_ds4_report.bThumbLY = 128;
            g_ds4_report.bThumbRX = 128;
            g_ds4_report.bThumbRY = 128;
            vigem_target_ds4_update(g_client, g_target, g_ds4_report);
        } else {
            XUSB_REPORT_INIT(&g_xusb_report);
            vigem_target_x360_update(g_client, g_target, g_xusb_report);
        }
        vigem_target_remove(g_client, g_target);
        vigem_target_free(g_target);
        g_target = NULL;
    }
    if (g_client) {
        vigem_disconnect(g_client);
        vigem_free(g_client);
        g_client = NULL;
    }
    printf("[vigem] shutdown complete\n");
}
