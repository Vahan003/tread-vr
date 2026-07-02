/*
 * kinematics.h — Differential drive kinematics
 *
 * Converts two tread velocities (vL, vR) in [-1, +1] into
 * a single (linear, angular) pair consumed by ViGEm.
 *
 *   linear  = (vL + vR) * 0.5     forward speed, signed
 *   angular = (vR - vL) * 0.5     turn rate, + = right (clockwise)
 *
 * Truth table:
 *   vL    vR    result
 *   +1    +1    straight forward
 *   -1    -1    straight backward
 *   -1    +1    rotate right in place
 *   +1    -1    rotate left in place
 *   +1     0    forward + curve left
 *   +0.5  +1    forward + soft curve right
 */
#ifndef TREADVR_KINEMATICS_H
#define TREADVR_KINEMATICS_H

typedef struct {
    float linear;   /* [-1, +1], + = forward */
    float angular;  /* [-1, +1], + = right */
} TreadOutput;

/*
 * Apply dead-zone, smoothing, curve, and differential kinematics
 * to a pair of raw tread velocities. Stateful (smoothing filters).
 * Call once per loop iteration.
 *
 *   vL_raw, vR_raw  - raw mouse deltas (typically -dyA, -dyB)
 *   sens_left       - per-tread sensitivity for left tread (default TREAD_SENS_LEFT)
 *   sens_right      - per-tread sensitivity for right tread (default TREAD_SENS_RIGHT)
 *   sens_master     - master sensitivity multiplier (default TREAD_SENSITIVITY_MASTER)
 *   speed_sens      - speed sensitivity, applied AFTER smoothing (default TREAD_SPEED_SENSITIVITY)
 *   dt              - delta time in seconds
 */
TreadOutput kinematics_update(float vL_raw, float vR_raw,
                              float sens_left, float sens_right, float sens_master,
                              float speed_sens,
                              float dt);

/* Reset smoothing state to zero. Call on recenter / disengage. */
void kinematics_reset(void);

#endif /* TREADVR_KINEMATICS_H */
