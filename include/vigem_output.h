/*
 * vigem_output.h — ViGEm virtual Xbox 360 controller output
 *
 * Creates a virtual Xbox 360 controller via the ViGEmBus driver
 * (https://github.com/ViGEm/ViGEmBus). Pushes (linear, angular)
 * as left-stick-Y and right-stick-X every loop iteration.
 *
 * SteamVR sees this as a normal Xbox controller and binds it
 * to locomotion / turn actions in the binding UI.
 */
#ifndef TREADVR_VIGEM_OUTPUT_H
#define TREADVR_VIGEM_OUTPUT_H

#include <stdint.h>

/*
 * Initialize ViGEm client and create the virtual Xbox 360 controller.
 * Returns 0 on success. The virtual pad appears in joy.cpl immediately.
 */
int vigem_init(void);

/*
 * Push a (linear, angular) sample to the virtual controller.
 * Both inputs are clamped to [-1, +1] internally.
 *
 *   linear  -> sThumbLY   (forward / back)
 *   angular -> sThumbRX   (turn right / left, + = right)
 *
 * Idle threshold is applied here: values below TREAD_IDLE_THRESHOLD
 * are reported as zero, so VR controllers can take over the same
 * SteamVR action when the treads are still.
 */
void vigem_emit(float linear, float angular);

/*
 * Push a 4-axis sample to the virtual controller. Used by non-REELS modes
 * (MONO, FPM, STEPPER) that need to control multiple axes independently.
 * All inputs clamped to [-1, +1] internally.
 *
 *   lx -> sThumbLX   (strafe left/right, + = right)
 *   ly -> sThumbLY   (forward / back, + = forward)
 *   rx -> sThumbRX   (turn right / left, + = right)
 *   ry -> sThumbRY   (unused by current modes, reserved)
 *
 * Idle threshold applied per-axis: values below TREAD_IDLE_THRESHOLD
 * become zero.
 */
void vigem_emit_axes(float lx, float ly, float rx, float ry);

/*
 * Destroy the virtual controller and disconnect the ViGEm client.
 */
void vigem_shutdown(void);

#endif /* TREADVR_VIGEM_OUTPUT_H */
