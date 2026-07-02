/*
 * modes.c — TreadVR locomotion modes (non-REELS)
 *
 * REELS mode uses kinematics.c unchanged. All other modes are implemented
 * here with their own signal processing (gain, deadzone, smoothing) using
 * the same constants from config.h.
 *
 * Sign conventions:
 *   - Mouse Y is positive downward (Windows convention)
 *   - Forward movement = negative Y, so we negate Y for forward
 *   - Strafe right = positive X
 *   - Rotation right (clockwise) = positive angular
 *
 * FPM strafe detection (per user spec):
 *   - One tread still (below deadzone) + other moving → strafe
 *     Right tread moving → strafe right (+), left tread moving → strafe left (-)
 *   - Both moving same direction → forward + rotation (reels-style), no strafe
 *   - Both moving opposite directions → rotation only, no strafe, no forward
 *   - Both still → all zero
 *
 * Stepper logic (per user spec):
 *   - forward = tread with max magnitude (NOT averaged)
 *   - Simulates alternating steps: planted tread (still) + stepping tread (moving)
 *     → body moves at stepping velocity
 *   - Forward/backward allowed, no rotation
 */
#include "modes.h"
#include "config.h"
#include <math.h>

/* Smoothing state — separate channels for tread velocities and mono axes */
static float vL_smooth = 0.0f;
static float vR_smooth = 0.0f;
static float forward_smooth = 0.0f;
static float strafe_smooth = 0.0f;

/* Still-detection epsilon. After deadzone, values below TREAD_DEADZONE are
 * already zero, so we use a small epsilon to handle floating-point edges. */
#define STILL_EPSILON  0.001f

static float clampf(float x, float lo, float hi) {
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

static float deadzonef(float x, float dz) {
    if (fabsf(x) < dz) return 0.0f;
    float s = (x < 0) ? -1.0f : 1.0f;
    return s * (fabsf(x) - dz) / (1.0f - dz);
}

/* Apply gain+sensitivity, clamp, deadzone, asymmetric exponential smoothing
 * to a raw delta. Uses the same constants as kinematics.c so behavior is
 * consistent. `sens` is the combined per-axis sensitivity (sens_left * master).
 * `speed_sens` is folded into the gain so it scales how much movement is
 * needed for full deflection — lower = need more movement, but CAN still
 * reach full deflection. The speed-proportional attack naturally handles
 * this: smaller targets ramp slower.
 *
 * SPEED-PROPORTIONAL ATTACK: attack tau divided by target magnitude.
 * Small targets ramp slowly (walking), large targets ramp fast (sprinting).
 *
 * SNAP-TO-ZERO ON RELEASE: when decelerating and smoothed value drops
 * below TREAD_RELEASE_SNAP, snap to zero. Prevents drift after physical
 * tread overshoot. See config.h for details. */
static float process_axis(float raw, float* smooth_state, float sens, float speed_sens, float dt) {
    float v = raw * TREAD_GAIN * sens * speed_sens;
    v = clampf(v, -1.0f, 1.0f);
    v = deadzonef(v, TREAD_DEADZONE);

    /* Speed-proportional asymmetric smoothing */
    float target_mag = fabsf(v);
    float clamp_mag = (target_mag > 0.1f) ? target_mag : 0.1f;
    float tau = (target_mag > fabsf(*smooth_state))
              ? (TREAD_SMOOTH_ATTACK_TAU / clamp_mag)
              : TREAD_SMOOTH_TAU;
    float k = 1.0f - expf(-dt / tau);
    *smooth_state += (v - *smooth_state) * k;

    /* Snap-to-zero on release */
    if (target_mag < fabsf(*smooth_state) && fabsf(*smooth_state) < TREAD_RELEASE_SNAP)
        *smooth_state = 0.0f;

    return *smooth_state;
}

void modes_reset(void) {
    vL_smooth = 0.0f;
    vR_smooth = 0.0f;
    forward_smooth = 0.0f;
    strafe_smooth = 0.0f;
}

const char* mode_name(TreadMode mode) {
    switch (mode) {
        case MODE_REELS:   return "REELS";
        case MODE_MONO:    return "MONO";
        case MODE_FPM:     return "FPM";
        case MODE_STEPPER: return "STEPPER";
        default:           return "UNKNOWN";
    }
}

const char* mono_axis_name(MonoAxis axis) {
    switch (axis) {
        case MONO_AXIS_BOTH: return "BOTH";
        case MONO_AXIS_X:    return "X (forward only)";
        case MONO_AXIS_Y:    return "Y (strafe only)";
        default:             return "UNKNOWN";
    }
}

AxisOutput modes_update(TreadMode mode, MonoAxis mono_axis,
                        float dxA, float dyA, float dxB, float dyB,
                        int active_is_a, int demo_mode,
                        float sens_left, float sens_right, float sens_master,
                        float speed_sens,
                        float dt) {
    AxisOutput out = {0, 0, 0, 0};

    /* ---- MODE_MONO: single device, WASD-style ----
     * In mono mode, only ONE device is used. The caller (main.c) has already
     * zeroed dyA/dxB for muted devices in demo mode. In non-demo, only A is
     * picked (B is 'n'). So we just use A's deltas — UNLESS A is muted
     * (demo only) or doesn't exist, in which case fall back to B.
     *
     * Note: mono mode requires exactly one device. main.c ensures this at
     * picker time. In demo mode with both picked, only A's input is read
     * by mono (B is ignored entirely — that's the spec for mono). */
    if (mode == MODE_MONO) {
        float dx = dxA;
        float dy = dyA;
        /* Mono uses master sensitivity (no per-tread concept since it's one device) */
        float sens = sens_master;

        if (mono_axis == MONO_AXIS_X) {
            /* Forward/backward only (mouse Y axis, negated) */
            float v = process_axis(-dy, &forward_smooth, sens, speed_sens, dt);
            out.ly = clampf(v, -1.0f, 1.0f);
        } else if (mono_axis == MONO_AXIS_Y) {
            /* Strafe left/right only (mouse X axis) */
            float v = process_axis(dx, &strafe_smooth, sens, speed_sens, dt);
            out.lx = clampf(v, -1.0f, 1.0f);
        } else {
            /* Both axes: Y → forward, X → strafe */
            float fy = process_axis(-dy, &forward_smooth, sens, speed_sens, dt);
            float fx = process_axis(dx, &strafe_smooth, sens, speed_sens, dt);
            out.ly = clampf(fy, -1.0f, 1.0f);
            out.lx = clampf(fx, -1.0f, 1.0f);
        }
        return out;
    }

    /* ---- FPM, STEPPER: get vL and vR from treads ---- */
    /* Axis mapping (consistent with REELS in main.c):
     *   Mouse Y (negated) drives tread velocity.
     *   Mouse forward (up, negative dy) → positive v → tread forward.
     *   Mouse backward (down, positive dy) → negative v → tread backward.
     * Device A is always the LEFT tread (vL), Device B is always the RIGHT (vR).
     *
     * Demo and non-demo behave identically here — main.c already applies
     * mute by zeroing dyA/dyB before calling this function. We just feed
     * both treads from their respective devices.
     */
    float vL_raw = -dyA;
    float vR_raw = -dyB;

    float vL = process_axis(vL_raw, &vL_smooth,
                            sens_left * sens_master, speed_sens, dt);
    float vR = process_axis(vR_raw, &vR_smooth,
                            sens_right * sens_master, speed_sens, dt);

    /* ---- MODE_FPM: forward + rotation + strafe ---- */
    if (mode == MODE_FPM) {
        float linear  = (vL + vR) * 0.5f;
        float angular = (vR - vL) * 0.5f;
        float strafe  = 0.0f;

        /* Detect strafe: one tread still, other moving.
         * "Still" = below deadzone (process_axis already zeroed it). */
        int l_still = fabsf(vL) < STILL_EPSILON;
        int r_still = fabsf(vR) < STILL_EPSILON;

        if (l_still && !r_still) {
            /* Left still, right moving → strafe right */
            strafe  = fabsf(vR);
            linear  = 0.0f;
            angular = 0.0f;
        } else if (r_still && !l_still) {
            /* Right still, left moving → strafe left */
            strafe  = -fabsf(vL);
            linear  = 0.0f;
            angular = 0.0f;
        }
        /* else: both moving (same or opposite) or both still →
         * keep linear/angular, no strafe.
         * Opposite directions naturally give linear≈0, angular=max. */

        out.ly = clampf(linear,  -1.0f, 1.0f);
        out.rx = clampf(angular, -1.0f, 1.0f);
        out.lx = clampf(strafe,  -1.0f, 1.0f);
        return out;
    }

    /* ---- MODE_STEPPER: max-magnitude forward only ---- */
    if (mode == MODE_STEPPER) {
        float forward;
        if (fabsf(vL) > fabsf(vR)) {
            forward = vL;
        } else {
            forward = vR;
        }
        /* Max-magnitude simulates alternating steps:
         * when one tread is still (0) and other moves, forward = moving tread's velocity.
         * When both move, forward = the larger one (the "stepping" foot). */
        out.ly = clampf(forward, -1.0f, 1.0f);
        return out;
    }

    /* Fallback (shouldn't reach — REELS handled in main.c via kinematics.c) */
    return out;
}
