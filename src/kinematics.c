/*
 * kinematics.c — Differential drive kinematics
 *
 * Pipeline per frame:
 *   raw vL, vR
 *     -> gain scale to [-1, +1]
 *     -> dead zone (small values -> 0)
 *     -> exponential smoothing (analog feel)
 *     -> response curve (optional)
 *     -> differential kinematics (linear, angular)
 *     -> output gain scaling
 */
#include "kinematics.h"
#include "config.h"
#include <math.h>

/* Smoothing state — kept internal so callers stay stateless */
static float vL_smooth = 0.0f;
static float vR_smooth = 0.0f;

static float clampf(float x, float lo, float hi) {
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

static float deadzonef(float x, float dz) {
    if (fabsf(x) < dz) return 0.0f;
    /* Rescale so we don't have a dead spot in the middle:
     * (x - sign*dz) / (1 - dz) */
    float s = (x < 0) ? -1.0f : 1.0f;
    return s * (fabsf(x) - dz) / (1.0f - dz);
}

static float curvef(float x, float exp) {
    if (exp == 1.0f) return x;
    float s = (x < 0) ? -1.0f : 1.0f;
    return s * powf(fabsf(x), exp);
}

void kinematics_reset(void) {
    vL_smooth = 0.0f;
    vR_smooth = 0.0f;
}

TreadOutput kinematics_update(float vL_raw, float vR_raw,
                              float sens_left, float sens_right, float sens_master,
                              float speed_sens,
                              float dt) {
    /* 1. Gain + sensitivity (combined, BEFORE clamp so sensitivity > 1.0
     *    actually makes the signal reach full speed with smaller deltas.
     *    speed_sens is folded into the gain — it scales how much physical
     *    movement is needed to reach full deflection. Lower speed_sens =
     *    need more movement for same in-game speed, but CAN still reach
     *    full deflection if you move fast enough. The speed-proportional
     *    attack naturally handles this: smaller targets ramp slower. */
    float vL = vL_raw * TREAD_GAIN * sens_left  * sens_master * speed_sens;
    float vR = vR_raw * TREAD_GAIN * sens_right * sens_master * speed_sens;

    /* 2. Clamp to [-1, +1] */
    vL = clampf(vL, -1.0f, 1.0f);
    vR = clampf(vR, -1.0f, 1.0f);

    /* 3. Dead zone */
    vL = deadzonef(vL, TREAD_DEADZONE);
    vR = deadzonef(vR, TREAD_DEADZONE);

    /* 4. Exponential smoothing (ASYMMETRIC + speed-proportional + snap-to-zero)
     *
     *    SPEED-PROPORTIONAL ATTACK: The attack tau is divided by the target
     *    magnitude, so small targets (walking) ramp up slowly while large
     *    targets (sprinting) ramp up fast. This gives speed control — tiny
     *    tread movements produce proportionally smaller output, while fast
     *    movements still reach full speed quickly.
     *
     *    SNAP-TO-ZERO ON RELEASE: When decelerating and the smoothed value
     *    drops below TREAD_RELEASE_SNAP, snap to zero immediately. This
     *    prevents drift after physical tread overshoot.
     *
     *    When accelerating (|target| > |smoothed|), use a very short tau
     *    so the output jumps to the target almost instantly — this lets
     *    full joystick deflection be reached immediately (fixes auto-sprint
     *    not triggering and mono mode feeling like constant speed).
     *    When decelerating (|target| < |smoothed|), use the normal tau
     *    so stopping feels smooth rather than jerky. */
    {
        float target_magL = fabsf(vL);
        float target_magR = fabsf(vR);

        /* Speed-proportional attack: divide tau by target magnitude.
         * Small target = longer tau (slow ramp = walking).
         * Large target = shorter tau (fast ramp = sprinting).
         * Clamp minimum to 0.1 to avoid division by zero and extreme values. */
        float clamp_magL = (target_magL > 0.1f) ? target_magL : 0.1f;
        float clamp_magR = (target_magR > 0.1f) ? target_magR : 0.1f;

        float tauL = (target_magL > fabsf(vL_smooth))
                   ? (TREAD_SMOOTH_ATTACK_TAU / clamp_magL)
                   : TREAD_SMOOTH_TAU;
        float tauR = (target_magR > fabsf(vR_smooth))
                   ? (TREAD_SMOOTH_ATTACK_TAU / clamp_magR)
                   : TREAD_SMOOTH_TAU;

        float kL = 1.0f - expf(-dt / tauL);
        float kR = 1.0f - expf(-dt / tauR);
        vL_smooth += (vL - vL_smooth) * kL;
        vR_smooth += (vR - vR_smooth) * kR;

        /* Snap-to-zero on release: if decelerating and below threshold, stop */
        if (target_magL < fabsf(vL_smooth) && fabsf(vL_smooth) < TREAD_RELEASE_SNAP)
            vL_smooth = 0.0f;
        if (target_magR < fabsf(vR_smooth) && fabsf(vR_smooth) < TREAD_RELEASE_SNAP)
            vR_smooth = 0.0f;
    }

    /* 5. Response curve */
    float vL_c = curvef(vL_smooth, TREAD_CURVE_EXP);
    float vR_c = curvef(vR_smooth, TREAD_CURVE_EXP);

    /* 6. Differential kinematics */
    TreadOutput out;
    out.linear  = (vL_c + vR_c) * KINE_LINEAR_GAIN  * OUTPUT_LINEAR_GAIN;
    out.angular = (vR_c - vL_c) * KINE_ANGULAR_GAIN * OUTPUT_ANGULAR_GAIN;

    /* 7. Final clamp */
    out.linear  = clampf(out.linear,  -1.0f, 1.0f);
    out.angular = clampf(out.angular, -1.0f, 1.0f);

    return out;
}
