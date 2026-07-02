/*
 * modes.h — TreadVR locomotion modes
 *
 * Modes (mutually exclusive — pick exactly one):
 *   --reels    Default. 2 treads → differential drive (linear + angular).
 *              Calls existing kinematics.c — base code untouched.
 *   --mono     Single device → WASD-style (forward + strafe, no rotation).
 *              Mouse Y → forward/back, mouse X → strafe left/right.
 *              Combines with --x (forward only) or --y (strafe only).
 *   --fpm      First-person movement. 2 treads → forward + rotation + strafe.
 *              Strafe detected when one tread is still and the other moves.
 *   --stepper  2 treads → forward only (max-magnitude), simulates bipedal
 *              walking. When one tread is still and other moves, body
 *              moves at the stepping tread's velocity.
 *
 * Flags (modifiers):
 *   --demo     Single active device, A/B switching, verbose on by default.
 *   --x        With --mono only: forward/backward (Y axis), no strafe.
 *   --y        With --mono only: strafe left/right (X axis), no forward.
 *
 * The REELS path uses kinematics.c + vigem_emit() unchanged.
 * All other modes use modes_update() + vigem_emit_axes().
 */
#ifndef TREADVR_MODES_H
#define TREADVR_MODES_H

typedef enum {
    MODE_REELS = 0,    /* Default: 2 treads, differential drive */
    MODE_MONO,         /* Single device, WASD-style */
    MODE_FPM,          /* First-person movement with strafe */
    MODE_STEPPER,      /* Bipedal stepping, forward only */
} TreadMode;

typedef enum {
    MONO_AXIS_BOTH = 0,   /* --mono (no --x or --y): forward + strafe */
    MONO_AXIS_X,          /* --mono --x: forward/backward only (Y axis) */
    MONO_AXIS_Y,          /* --mono --y: strafe left/right only (X axis) */
} MonoAxis;

/* Output struct for non-REELS modes. All values in [-1, +1].
 * Maps to Xbox 360 controller thumbsticks:
 *   lx → ThumbLX (strafe left/right)
 *   ly → ThumbLY (forward/backward)
 *   rx → ThumbRX (rotation turn left/right)
 *   ry → ThumbRY (unused, always 0) */
typedef struct {
    float lx;
    float ly;
    float rx;
    float ry;
} AxisOutput;

/*
 * Compute per-mode output from raw mouse deltas.
 *
 * For MODE_MONO: uses only the active device's dx/dy.
 * For MODE_FPM / MODE_STEPPER: uses both devices' dx (or active device's
 *   dx/dy in demo mode, same mapping as REELS demo: dx→vL, dy→vR).
 * For MODE_REELS: this function is NOT called — main.c uses kinematics.c
 *   directly to preserve base code unchanged.
 *
 * Applies: gain, deadzone, smoothing (same constants as kinematics.c).
 * Does NOT apply idle threshold — that's done in vigem_emit_axes().
 *
 *   mode         - which locomotion mode
 *   mono_axis    - axis restriction for MODE_MONO (ignored otherwise)
 *   dxA, dyA     - raw deltas from Device A this frame
 *   dxB, dyB     - raw deltas from Device B this frame
 *   active_is_a  - 1 if Device A is active (demo mode), 0 if B
 *   demo_mode    - 1 if demo mode active (affects which device feeds vL/vR)
 *   sens_left    - per-tread sensitivity for left tread (default TREAD_SENS_LEFT)
 *   sens_right   - per-tread sensitivity for right tread (default TREAD_SENS_RIGHT)
 *   sens_master  - master sensitivity multiplier (default TREAD_SENSITIVITY_MASTER)
 *   speed_sens   - speed sensitivity, applied AFTER smoothing (default TREAD_SPEED_SENSITIVITY)
 *   dt           - delta time in seconds
 */
AxisOutput modes_update(TreadMode mode, MonoAxis mono_axis,
                        float dxA, float dyA, float dxB, float dyB,
                        int active_is_a, int demo_mode,
                        float sens_left, float sens_right, float sens_master,
                        float speed_sens,
                        float dt);

/* Reset all smoothing state. Call on mode change or recenter. */
void modes_reset(void);

/* Human-readable mode name for logging. */
const char* mode_name(TreadMode mode);

/* Human-readable mono axis name for logging. */
const char* mono_axis_name(MonoAxis axis);

#endif /* TREADVR_MODES_H */
