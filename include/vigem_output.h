/*
 * vigem_output.h — ViGEm virtual controller output
 *
 * Creates a virtual gamepad via the ViGEmBus driver
 * (https://github.com/ViGEm/ViGEmBus). Supports Xbox 360, Xbox Series S/X,
 * and DualShock 4 controllers. Pushes (linear, angular) as thumbstick
 * values every loop iteration.
 *
 * SteamVR sees the virtual controller and binds it to locomotion / turn
 * actions in the binding UI.
 */
#ifndef TREADVR_VIGEM_OUTPUT_H
#define TREADVR_VIGEM_OUTPUT_H

#include <stdint.h>

/*
 * Virtual device types supported by TreadVR.
 * ViGEmBus natively supports Xbox 360 and DualShock 4 targets.
 * Xbox Series S/X uses the same XInput protocol as Xbox 360 but with
 * different VID/PID. Steam and Generic are stubs for future expansion.
 */
typedef enum {
    VDEV_XBOX360 = 0,       /* Default — widest game support, XInput */
    VDEV_XBOX_SERIES,       /* Xbox Series S/X — XInput with Series VID/PID */
    VDEV_DS4,               /* DualShock 4 — for games with native DS4 support */
    VDEV_STEAM,             /* Stub — Steam Controller (falls back to Xbox 360) */
    VDEV_GENERIC,           /* Stub — Generic DirectInput (falls back to Xbox 360) */
} VirtualDeviceType;

/* Human-readable name for each device type. */
const char* vdev_name(VirtualDeviceType type);

/* Short flag name for --virtual_device (e.g., "xbox360", "ds4"). */
const char* vdev_flag_name(VirtualDeviceType type);

/* Parse a flag name string into a VirtualDeviceType.
 * Returns -1 if unknown. */
int vdev_parse(const char* name);

/*
 * Initialize ViGEm client and create the virtual controller.
 * `device_type` selects which virtual device to create.
 * Returns 0 on success. The virtual pad appears in joy.cpl immediately.
 */
int vigem_init(VirtualDeviceType device_type);

/*
 * Push a (linear, angular) sample to the virtual controller.
 * Both inputs are clamped to [-1, +1] internally.
 *
 *   linear  -> forward / back (ThumbLY on Xbox, bThumbLY on DS4)
 *   angular -> turn right / left, + = right (ThumbRX / bThumbRX)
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
 *   lx -> strafe left/right, + = right (ThumbLX / bThumbLX)
 *   ly -> forward / back, + = forward (ThumbLY / bThumbLY)
 *   rx -> turn right / left, + = right (ThumbRX / bThumbRX)
 *   ry -> unused by current modes, reserved (ThumbRY / bThumbRY)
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
