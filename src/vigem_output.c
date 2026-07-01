/*
 * vigem_output.c — ViGEm virtual Xbox 360 controller output
 *
 * Requires ViGEmBus driver installed: https://github.com/ViGEm/ViGEmBus/releases
 * Requires ViGEmClient C library:    https://github.com/ViGEm/ViGEmClient
 *
 * The virtual controller appears in Windows joy.cpl the moment vigem_init()
 * succeeds. SteamVR enumerates it as a regular Xbox 360 pad and exposes it
 * in the binding UI.
 *
 * Idle threshold: when |linear| and |angular| are both below
 * TREAD_IDLE_THRESHOLD, we emit zero. This lets VR controllers take over
 * the same SteamVR action (sum semantics in legacy bindings) without
 * conflict.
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

static PVIGEM_CLIENT g_client = NULL;
static PVIGEM_TARGET g_target = NULL;
static XUSB_REPORT   g_report;

int vigem_init(void) {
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

    g_target = vigem_target_x360_alloc();
    if (!g_target) {
        fprintf(stderr, "[vigem] vigem_target_x360_alloc failed\n");
        vigem_disconnect(g_client);
        vigem_free(g_client);
        g_client = NULL;
        return 1;
    }

    /* Optional: set custom VID/PID so SteamVR identifies it as "TreadVR"
     * instead of generic Xbox 360 Controller. */
    vigem_target_set_vid(g_target, VIGEM_VENDOR_ID);
    vigem_target_set_pid(g_target, VIGEM_PRODUCT_ID);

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

    XUSB_REPORT_INIT(&g_report);

    printf("[vigem] Virtual Xbox 360 controller created\n");
    printf("[vigem] Open joy.cpl to verify it appears\n");
    return 0;
}

void vigem_emit(float linear, float angular) {
    if (!g_client || !g_target) return;

    /* Clamp inputs */
    if (linear  >  1.0f) linear  =  1.0f;
    if (linear  < -1.0f) linear  = -1.0f;
    if (angular >  1.0f) angular =  1.0f;
    if (angular < -1.0f) angular = -1.0f;

    /* Idle threshold: when treads are still, emit zero so VR controllers
     * bound to the same action can drive the game. */
    if (fabsf(linear)  < TREAD_IDLE_THRESHOLD) linear  = 0.0f;
    if (fabsf(angular) < TREAD_IDLE_THRESHOLD) angular = 0.0f;

    /* Map to Xbox 360 thumbstick range [-32768, +32767] */
    g_report.sThumbLY = (SHORT)(linear  * 32767.0f);
    g_report.sThumbRX = (SHORT)(angular * 32767.0f);

    /* ThumbLX and ThumbRY stay at 0 — we don't use them.
     * Buttons, triggers, bumpers all stay at 0 too. */

    vigem_target_x360_update(g_client, g_target, g_report);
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

    /* Idle threshold per-axis */
    if (fabsf(lx) < TREAD_IDLE_THRESHOLD) lx = 0.0f;
    if (fabsf(ly) < TREAD_IDLE_THRESHOLD) ly = 0.0f;
    if (fabsf(rx) < TREAD_IDLE_THRESHOLD) rx = 0.0f;
    if (fabsf(ry) < TREAD_IDLE_THRESHOLD) ry = 0.0f;

    g_report.sThumbLX = (SHORT)(lx * 32767.0f);
    g_report.sThumbLY = (SHORT)(ly * 32767.0f);
    g_report.sThumbRX = (SHORT)(rx * 32767.0f);
    g_report.sThumbRY = (SHORT)(ry * 32767.0f);

    vigem_target_x360_update(g_client, g_target, g_report);
}

void vigem_shutdown(void) {
    if (g_target && g_client) {
        /* Zero out sticks before removal */
        XUSB_REPORT_INIT(&g_report);
        vigem_target_x360_update(g_client, g_target, g_report);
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
