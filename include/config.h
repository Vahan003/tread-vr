/*
 * config.h — TreadVR runtime configuration
 *
 * All tunable values live here. Edit, recompile, re-run.
 * No runtime config file by design: this is a low-latency daemon
 * and we want the compiler to inline the gains.
 */
#ifndef TREADVR_CONFIG_H
#define TREADVR_CONFIG_H

/* ---- Input ---- */

/* Multiplier from raw mouse dx to normalized tread velocity [-1, +1].
 * A typical mouse reports ~400 counts per cm of physical movement.
 * 0.020 means ~50 counts = full speed — tuned for regular non-gaming mice
 * which produce smaller deltas per frame than dedicated tread hardware.
 */
#define TREAD_GAIN             0.020f

/* Ignore deltas below this fraction of full-scale. Kills idle noise. */
#define TREAD_DEADZONE         0.05f

/* When the smoothed tread velocity is below this, emit zero to ViGEm.
 * This is the "idle threshold" that lets VR controllers take over
 * when the treads are still. Must be >= TREAD_DEADZONE. */
#define TREAD_IDLE_THRESHOLD   0.03f

/* Exponential smoothing time constant, in seconds.
 * Lower = more responsive, higher = more stable.
 * 0.03s is tuned for regular mice — keeps responsiveness high while
 * still killing sub-frame jitter. Original 0.10s was too sluggish
 * for hand-driven input (averaged peaks down too much).
 *
 * ASYMMETRIC SMOOTHING: We use separate time constants for attack
 * (accelerating toward target) and release (decelerating toward 0).
 * Attack is very fast (near-instant) so full-speed is reached immediately
 * — this fixes auto-sprint not triggering and mono mode feeling constant-speed.
 * Release is moderate so stopping feels smooth, not jerky.
 *
 * TREAD_SMOOTH_TAU is kept for backwards compatibility — it's used as
 * the release time constant. Set TREAD_SMOOTH_ATTACK_TAU to the same
 * value to disable asymmetry (revert to symmetric smoothing).
 */
#define TREAD_SMOOTH_TAU           0.03f   /* Release: deceleration smoothing */
#define TREAD_SMOOTH_ATTACK_TAU    0.005f  /* Attack: near-instant acceleration */

/* Speed sensitivity multiplier.
 * Controls how much physical tread movement translates to in-game speed.
 * Applied AFTER smoothing (unlike TREAD_SENS_* which is applied BEFORE
 * smoothing to scale the target). This separation ensures that changing
 * speed sensitivity does NOT affect the speed-proportional attack timing.
 *
 * Default 0.1 = 10x lower than the original 1.0, giving finer speed control.
 * Increase to 0.3 or 0.5 for faster in-game movement, decrease for more
 * precise walking. Can be changed at runtime with the 'P' key. */
#define TREAD_SPEED_SENSITIVITY    0.1f

/* Snap-to-zero threshold for release phase.
 * When decelerating (|target| < |smoothed|) and the smoothed value
 * drops below this threshold, snap to zero immediately. This prevents
 * drift after physical tread overshoot — the tread may move slightly
 * backward after stopping, and without this the character would
 * continue moving for ~90ms. With this, the character stops instantly
 * once speed drops below the threshold.
 * Set to 0.0 to disable snap-to-zero. */
#define TREAD_RELEASE_SNAP         0.08f

/* Optional response curve exponent. 1.0 = linear, 1.5 = softer near center.
 * Most VR games apply their own curve, so 1.0 is a good default. */
#define TREAD_CURVE_EXP        1.0f

/* ---- Sensitivity ---- */

/* Per-tread sensitivity multipliers. Applied AFTER gain and deadzone,
 * BEFORE smoothing. Useful for:
 *   - Compensating for one mouse being physically harder to spin
 *   - Matching two mice with different CPI sensors
 *   - Making one tread feel heavier than the other (like a real hoverboard)
 *
 * 1.0f = no per-tread adjustment (default).
 * 0.5f = half sensitivity. 2.0f = double sensitivity.
 *
 * Note: this scales the per-tread velocity BEFORE the differential math,
 * so it affects both linear AND angular output for that tread.
 * For global speed control, use TREAD_SENSITIVITY_MASTER instead. */
#define TREAD_SENS_LEFT        1.0f
#define TREAD_SENS_RIGHT       1.0f

/* Master sensitivity multiplier. Applied AFTER per-tread sensitivity,
 * BEFORE smoothing. Use this for global speed adjustments without
 * changing the per-tread balance.
 *
 * 1.0f = no adjustment (default).
 * 0.5f = half speed. 2.0f = double speed. */
#define TREAD_SENSITIVITY_MASTER  1.0f

/* ---- Kinematics ---- */

/* Differential drive: convert (vL, vR) to (linear, angular).
 * The 0.5 factor keeps both in [-1, +1] when inputs are in [-1, +1].
 * If you want one to dominate, scale here. */
#define KINE_LINEAR_GAIN       0.5f
#define KINE_ANGULAR_GAIN      0.5f

/* Optional per-axis output scaling. Lets you make turning slower
 * than walking, like a real hoverboard. 1.0 = no extra scaling. */
#define OUTPUT_LINEAR_GAIN     1.0f
#define OUTPUT_ANGULAR_GAIN    1.0f

/* ---- Loop ---- */

/* Main loop frequency in Hz. 250 Hz is a good balance:
 * fast enough to feel responsive, slow enough to not peg a CPU core. */
#define LOOP_HZ                250

/* ---- Demo mode ---- */

/* When --demo flag is used, verbose logging starts ON.
 * User can press 'V' to toggle off. */
#define DEMO_MODE_DEFAULT_VERBOSE  1

/* ---- ViGEm ---- */

/* Vendor/Product ID for the virtual Xbox 360 controller.
 * Default is the standard Xbox 360 wired controller IDs. */
#define VIGEM_VENDOR_ID        0x045E
#define VIGEM_PRODUCT_ID       0x028E

/* ---- Device selection ---- */

/* If non-zero, only mice matching this VID/PID are auto-assigned.
 * Zero = pick the first two mice found, left = lowest handle.
 * Set in code or override via command line: --left <vid:pid> --right <vid:pid> */
#define AUTO_ASSIGN_VID_PID    0

#endif /* TREADVR_CONFIG_H */
