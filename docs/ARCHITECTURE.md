# Architecture — Why each piece exists

This document explains the design decisions and the alternatives that were considered. If you want to modify the project, read this first.

## The problem

You have 2 USB mice. Each mouse produces a stream of relative motion events. You want to merge them into a single virtual gamepad that SteamVR games can use for locomotion, with hoverboard-style differential drive kinematics.

The hard parts:
1. Windows merges all mice into one cursor by default — getting per-device events requires RawInput
2. Reading from two devices concurrently without input lag from synchronization
3. Producing output that SteamVR games accept universally
4. Coexisting with the player's real VR controllers (not fighting them for control)

## Layer 1 — Per-device input (mouse_input.c)

### Why RawInput

| Method | Per-device? | Status | Verdict |
|---|---|---|---|
| WM_MOUSEMOVE | No — all mice merge | Active | Useless for 2-mouse scenario |
| DirectInput | Yes | Deprecated since Windows Vista | Unreliable on modern Windows |
| RawInput | Yes | Active, recommended by Microsoft | Used |
| Mouse hook (SetWindowsHookEx) | Yes | Works but lower-level than needed | Overkill |

RawInput with `RIDEV_INPUTSINK` flag delivers `WM_INPUT` messages with the source device's `hDevice` attached. The `INPUTSINK` flag means we receive events even when our window is not focused, so the daemon can run in the background while the VR game is in the foreground.

### Why one thread per mouse

Each mouse needs its own message pump (WM_INPUT is delivered per-thread). Two options:

1. **One thread, one window, both mice's events arrive in the same queue** — you filter by `hDevice` in the handler. Simpler, but if one mouse produces a burst of events, the other's latency increases.
2. **One thread per mouse, each with its own hidden window** — true parallelism, no head-of-line blocking. Used.

Option 2 is slightly more complex but eliminates any cross-mouse latency. For a 250 Hz daemon driving VR locomotion, latency consistency matters more than code simplicity.

### Why atomic_exchange for the merge

```c
long dxL = atomic_exchange(&g_mice[0].dx, 0);
```

This is the entire merge. It atomically:
1. Reads the current accumulated dx
2. Sets the accumulator to 0
3. Returns the previous value

No lock, no mutex, no race condition. The mouse thread can be in the middle of `atomic_fetch_add` when the main loop calls `atomic_exchange` — both operations are atomic, so the result is always consistent: either the main loop sees the increment or it doesn't, but it never sees a partial state.

Alternatives considered:
- **Mutex** — adds 5-50μs per snapshot, 1250-12500μs/sec at 250 Hz. Unacceptable for VR latency.
- **Lock-free queue** — overkill for a single counter. We don't need ordering, just a latest-value snapshot.
- **Double buffering** — works but requires twice the memory and careful synchronization. Atomics are simpler.

`atomic_exchange` is the right primitive: it's a single x86 `XCHG` instruction, ~10 nanoseconds.

### Why message-only windows

We create windows with `HWND_MESSAGE` parent. They have no UI, don't appear in the taskbar, and don't steal focus. They exist solely to receive `WM_INPUT` messages, which require a window handle.

## Layer 2 — Kinematics (kinematics.c)

### Pipeline

```
raw vL, vR
  → gain scale (mouse counts → [-1, +1])
  → clamp
  → dead zone (small values → 0)
  → exponential smoothing (analog feel)
  → response curve (optional, default linear)
  → differential drive math
  → output gain scaling
  → final clamp
```

### Why dead zone BEFORE smoothing

If you smooth first, idle mouse noise (±2 counts) gets averaged into a small persistent non-zero value that never quite reaches zero. Dead-zone first kills the noise, then smoothing gives you a clean analog signal that settles to exactly 0 when the user stops.

### Why exponential smoothing specifically

`v += (target - v) * (1 - exp(-dt / tau))`

This is frame-rate independent. Whether you run at 90 Hz, 250 Hz, or 500 Hz, the smoothing behavior is identical for a given `tau`. Other common smoothing approaches (fixed lerp factor, moving average) change behavior with frame rate.

`tau = 0.10s` means the signal reaches ~63% of target in 100ms. This feels analog without lag. For VR, lower is better — VR users are sensitive to latency. 0.05-0.15s is the sweet spot.

### Why differential drive

```
linear  = (vL + vR) * 0.5
angular = (vR - vL) * 0.5
```

This is the standard kinematics for tanks, rovers, and hoverboards. It maps naturally to the physical intuition:

| vL | vR | linear | angular | Result |
|---|---|---|---|---|
| +1 | +1 | +1 | 0 | Straight forward |
| -1 | -1 | -1 | 0 | Straight backward |
| -1 | +1 | 0 | +1 | Rotate right in place |
| +1 | -1 | 0 | -1 | Rotate left in place |
| +1 | 0 | +0.5 | -0.5 | Forward + curve left |
| +0.5 | +1 | +0.75 | +0.25 | Forward + soft curve right |

The 0.5 factor keeps both outputs in `[-1, +1]` when inputs are in `[-1, +1]`. If you want one to dominate, scale here (via `KINE_LINEAR_GAIN` / `KINE_ANGULAR_GAIN`).

## Layer 3 — Output (vigem_output.c)

### Why ViGEm virtual Xbox controller

> **Note (2026):** ViGEmBus was archived in December 2023. This decision is documented in [`VIGEM_EOL.md`](VIGEM_EOL.md). The summary: v1.22.0 (the last release) removed the auto-updater and has no security risk; the signed driver still works on Windows 10/11; the dependency is isolated to `src/vigem_output.c` (~80 lines) so migration is contained. The long-term migration target is RP2040 hardware HID. ViGEm remains the best software-only option available today.

| Output method | SteamVR games that accept it | Difficulty | Verdict |
|---|---|---|---|
| ViGEm Xbox 360 | ~95% (all that support controller locomotion) | Easy | Used (archived but functional) |
| Nefarius VirtualPad | Unknown — commercial, B2B only | N/A | Not available to individuals |
| vJoy DirectInput | Older games only | Medium | Not recommended alone |
| vJoy + x360ce | Most games (via x360ce bridge) | Medium | Fallback if ViGEm breaks |
| SendInput keyboard (WASD) | Games with KB+M support | Easy but limited | No analog values |
| Interception (driver-level KB+M) | All games | Hard, anti-cheat risk | Overkill |
| RP2040 hardware HID | All games (real Xbox controller) | Medium (~$5 hardware) | Long-term migration target |
| OpenVR driver (pose injection) | All games, but invasive | Very hard | Path B, not needed for v1 |

ViGEm creates a real virtual gamepad that Windows enumerates like any USB controller. SteamVR sees it as "Xbox 360 Controller" and exposes it in the binding UI. As of 2026, no equivalent software-only library exists with the same compatibility and ease of use — VirtualPad is B2B-only, vJoy requires x360ce as a bridge, and SendInput loses analog values. The RP2040 hardware path eliminates the dependency entirely but requires physical hardware.

### Why Xbox 360 specifically (not Xbox One or DualShock 4)

Xbox 360 controller uses XInput, which is the de facto standard for PC gamepad support. Every game that supports controllers supports XInput. Xbox One (also XInput) works too, but the Xbox 360 product ID is the most widely recognized.

DualShock 4 would require emulating Sony's HID protocol, which is more complex and less compatible.

### Idle threshold — the key to VR controller coexistence

```c
if (fabsf(linear)  < TREAD_IDLE_THRESHOLD) linear  = 0.0f;
if (fabsf(angular) < TREAD_IDLE_THRESHOLD) angular = 0.0f;
```

Without this, two things go wrong:

1. **Drift** — mouse optical sensors produce 1-3 counts of noise even when still. After gain scaling, that's 0.005-0.015. Small, but non-zero. SteamVR sees it as "player pushing stick slightly" and the avatar drifts.

2. **VR controller lockout** — in games that sum inputs (most legacy bindings), a constant tiny non-zero from the treads gets added to the VR controller's input. If the VR controller reports 0 (player not touching it), the treads' 0.005 still pushes the avatar. If the player then pushes the VR controller, the values sum, which is fine — but if the player expects "VR controller is in control when I'm not touching treads", they get drift.

The idle threshold makes the treads go fully silent when not in use. SteamVR then sees zero from the virtual controller, and the VR controller can drive the same action without interference.

### Why not also output a virtual keyboard (WASD)

Some games don't support controllers well. Adding WASD output would cover them. But:

1. Keyboard output is binary (key down / key up), not analog — you lose the speed control that's the whole point of treads
2. Most VR games support Xbox controllers — the niche that needs WASD is tiny
3. Adds complexity (need to send both outputs, sync state)

Skip it. If a game truly doesn't support Xbox controllers, it's probably roomscale-only and needs Path B (OpenVR driver) anyway.

## What's deliberately NOT in v1

### OpenVR driver (Path B)

Poses-as-input instead of sticks-as-input. Makes the game think the HMD is physically moving. Required only for:
- Roomscale-only games with no locomotion input
- Commercial treadmills that want the "real walking" marketing pitch

For 95% of SteamVR games, Path A is sufficient. Path B can be added later as a separate component that reads from the same daemon via a named pipe.

### Per-game config profiles

The static `config.h` works for almost everyone. Adding runtime config loading adds complexity without much benefit. If you need it, add an INI parser to `main.c` and load values before the main loop.

### Bluetooth mouse support

BT mice enumerate differently and have higher latency. Wired USB mice are recommended. If you must use BT, it should work — RawInput doesn't care about the transport — but expect 10-30ms additional latency.

### Hot-plug detection

If you unplug a mouse and plug it back in, the daemon needs a restart. Adding hot-plug support requires watching for `WM_DEVICECHANGE` and re-enumerating. Left for v2.

### GUI

Command-line is sufficient for a daemon. A system tray icon with start/stop would be nice but adds significant code. Left for v2.

## Performance characteristics

| Metric | Value |
|---|---|
| Main loop frequency | 250 Hz (configurable) |
| CPU usage | <1% on a modern CPU |
| Input latency (mouse event → ViGEm emit) | <5ms typical, <10ms worst case |
| Memory usage | ~5MB |
| Binary size | ~80KB |

The 250 Hz loop is the right balance: fast enough that VR games (running at 90-144 Hz) always see a fresh value, slow enough that CPU usage is negligible. Increasing to 500 Hz halves latency but doubles CPU usage for no perceptible benefit.

## Security and anti-cheat considerations

ViGEm is a user-mode virtual device. It does not:
- Inject code into games
- Hook any APIs
- Modify game files
- Use kernel-mode drivers (the ViGEmBus driver is signed and well-known)

### ViGEmBus archived status (December 2023)

ViGEmBus was archived by its author due to a trademark conflict. See [`VIGEM_EOL.md`](VIGEM_EOL.md) for full details. Key points:

- v1.22.0 (the version `install_vigem.bat` installs) **removed the auto-updater component entirely** — no IP-leak security risk
- The driver itself is WHQL-signed and works on Windows 10/11
- No future patches, but no patches have been needed in 2.5 years
- The ViGEm dependency is isolated to `src/vigem_output.c` (~80 lines), making future migration cheap

### Anti-cheat compatibility

Most anti-cheat systems (VAC, Easy Anti-Cheat in non-aggressive mode) ignore ViGEm. However:
- **Riot Vanguard** may flag ViGEm — competitive games like Valorant are not recommended
- **BattlEye** in aggressive mode may flag it — some multiplayer games may kick you
- **EAC** generally ignores it — most VR games use EAC in non-aggressive mode

For single-player VR games (the vast majority of the SteamVR catalog), there is zero risk. For multiplayer VR games (Pavlov, POP: ONE, Echo VR), test before relying on it.

## Alternative hardware paths

The daemon doesn't care where the inputs come from, as long as they appear as two separate mouse devices to Windows. Alternatives to two USB mice:

1. **Trackball + mouse** — works, ergonomic for desk use
2. **Arduino Pro Micro + 2 rotary encoders** — presents as a single gamepad with 2 axes; would need to switch the daemon from RawInput to XInput reading, but the kinematics and ViGEm output are unchanged
3. **Foot pedals with HID mouse profile** — works if they enumerate as separate mice
4. **Drawing tablet + mouse** — tablet's pen input can enumerate as a separate HID device

The architecture is intentionally hardware-agnostic at the input layer. Swapping input sources requires changes only to `mouse_input.c`; the rest of the pipeline is unchanged.
