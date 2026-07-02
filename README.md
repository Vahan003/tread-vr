# TreadVR

Dual-mouse to virtual gamepad for SteamVR. Supports Xbox 360, Xbox Series S/X, and DualShock 4 virtual controllers. Drives a hoverboard-style differential tread interface into any SteamVR game that supports gamepad locomotion.

```
[Tread Mouse A]──┐                              ┌─ ViGEm virtual controller ─→ SteamVR locomotion
                 ├─ Interception/RawInput ─ Merge ─┤    (Xbox 360 / Xbox Series / DS4)
[Tread Mouse B]──┘                              └─ Game does NOT see tread mice (Interception mode)
```

## How it works

TreadVR reads two USB mice independently (one per tread), merges their deltas using lock-free atomics, applies differential-drive kinematics (`linear = (vL + vR) * 0.5`, `angular = (vR - vL) * 0.5`), and emits the result to a ViGEm virtual gamepad. SteamVR binds this controller to locomotion/turn actions.

### Virtual device types

| Device | Flag | Description |
|---|---|---|
| **Xbox 360** (default) | `--virtual_device xbox360` | Widest game support, XInput |
| **Xbox Series S/X** | `--virtual_device xbox_series` | XInput with Series VID/PID |
| **DualShock 4** | `--virtual_device ds4` | For games with native DS4 support |
| Steam Controller | `--virtual_device steam` | Stub — falls back to Xbox 360 |
| Generic DirectInput | `--virtual_device generic` | Stub — falls back to Xbox 360 |

When no `--virtual_device` flag is given, an interactive picker appears before mouse device selection.

### Input modes

- **RawInput** (default) — reads mice via Windows RawInput API. No admin required. Games CAN see the tread mice via their own RawInput.
- **Interception** — reads mice via the Interception kernel filter driver. Requires admin. Games CANNOT see the tread mice — events are swallowed before they reach the Windows mouse stack.

## Project structure

```
TreadVR/
├── include/
│   ├── config.h              # All tunable values (gain, deadzone, smoothing, sensitivity)
│   ├── kinematics.h          # Differential drive kinematics (REELS mode)
│   ├── modes.h               # Locomotion modes (reels/mono/fpm/stepper)
│   ├── mouse_input.h         # RawInput + Interception reader interface
│   └── vigem_output.h        # ViGEm virtual controller interface (Xbox360/DS4/Series)
├── src/
│   ├── main.c                # Entry point, 250Hz loop, console UI, all key handlers
│   ├── mouse_input.c         # RawInput pump + Interception pump (dynamic DLL load)
│   ├── kinematics.c          # Dead-zone, smoothing, curve, differential drive
│   ├── vigem_output.c        # ViGEm client + Xbox/DS4/Series device support
│   └── modes.c               # MONO/FPM/STEPPER mode logic
├── tools/
│   ├── configure_hidhide.c   # Standalone HidHide config tool (optional)
│   └── build_configure_hidhide.bat
├── docs/
│   ├── VIGEM_EOL.md          # ViGEmBus archived status
│   ├── STEAMVR_SETUP.md      # SteamVR binding walkthrough
│   ├── HIDHIDE_SETUP.md      # HidHide setup guide (optional)
│   └── ARCHITECTURE.md       # Design decisions and alternatives
├── install_vigem.bat         # ViGEmBus v1.22.0 installer
├── install_hidhide.bat       # HidHide driver installer (optional)
├── install_interception.bat  # Interception driver installer (game isolation)
├── setup.bat                 # All-in-one installer + builder
├── CMakeLists.txt            # CMake build
├── build.bat                 # Standalone build with cl.exe (no CMake needed)
└── README.md                 # This file
```

## Prerequisites

### 1. ViGEmBus driver (required)

ViGEmBus creates the virtual Xbox 360 controller. It is archived but functional — v1.22.0 removed the auto-updater, so there is no security risk.

**Easy install:**
```bat
install_vigem.bat
```

**Manual install:** Download `ViGEmBus_1.22.0_x64_x86_arm64.exe` from https://github.com/nefarius/ViGEmBus/releases/tag/v1.22.0

### 2. ViGEmClient SDK (required, build from source)

The ViGEmClient SDK is not distributed as binaries — you must build it from source.

1. Clone: `git clone https://github.com/nefarius/ViGEmClient.git`
2. Open `ViGEmClient.sln` in Visual Studio 2022
3. Set configuration to **Release | x64**
4. Build the ViGEmClient project
5. Copy the output to the SDK location:
   ```bat
   mkdir "C:\Program Files\ViGEm Client\SDK\include"
   mkdir "C:\Program Files\ViGEm Client\SDK\lib\x64"
   xcopy /E /I "C:\path\to\ViGEmClient\include\ViGEm" "C:\Program Files\ViGEm Client\SDK\include\ViGEm\"
   copy "C:\path\to\ViGEmClient\bin\Release\x64\ViGEmClient.lib" "C:\Program Files\ViGEm Client\SDK\lib\x64\"
   ```
6. Set environment variable:
   ```bat
   setx VIGEM_CLIENT_SDK "C:\Program Files\ViGEm Client\SDK"
   ```
7. Close and reopen your terminal

**Important:** The actual header filename is `ViGEmClient.h`, NOT `Client.h`. If you see `Client.h` references in older docs, ignore them.

### 3. Visual Studio 2022 (required for building)

Install Visual Studio 2022 Community with the "Desktop development with C++" workload.

### 4. Interception driver (optional, for game isolation)

Interception blocks tread mice from being seen by games. Without it, games using RawInput will detect your tread mice and move the camera.

**Install:**
```bat
install_interception.bat
```

This downloads Interception, installs the kernel driver (requires admin), copies `interception.dll` to `build/`, and prompts for reboot.

After reboot, run TreadVR with `--interception` flag (requires admin) or press `I` at runtime.

### 5. HidHide driver (optional, alternative isolation)

HidHide hides HID devices from applications at the kernel level. It works for some games but NOT for games using RawInput directly. Interception is the recommended solution.

**Install:**
```bat
install_hidhide.bat
```

## Building

### Option A — build.bat (simplest)

Open "x64 Native Tools Command Prompt for VS 2022":
```bat
cd TreadVR
build.bat
```

Produces `build\TreadVR.exe` and `build\configure_hidhide.exe`.

### Option B — CMake

```bat
cd TreadVR
mkdir build && cd build
cmake -G "Visual Studio 17 2022" -A x64 ..
cmake --build . --config Release
```

## Modes

| Mode | Flag | Input | Output (Xbox axes) | Combines with |
|---|---|---|---|---|
| **Reels** (default) | `--reels` | 2 treads | ThumbLY=linear, ThumbRX=angular | `--demo`, `--interception` |
| **Mono** | `--mono` | 1 device | ThumbLY=forward, ThumbLX=strafe | `--demo`, `--x`, `--y`, `--interception` |
| **FPM** | `--fpm` | 2 treads | ThumbLY=forward, ThumbRX=rotation, ThumbLX=strafe | `--demo`, `--interception` |
| **Stepper** | `--stepper` | 2 treads | ThumbLY=forward (max-magnitude) | `--demo`, `--interception` |

### Mode details

**`--reels` (default)** — Hoverboard-style differential drive. Mouse Y (negated) drives tread velocity. Device A = left tread, Device B = right tread. Both forward = straight ahead; opposite directions = rotate in place.

**`--mono`** — Single-device WASD-style. Mouse Y (negated) → forward/backward, mouse X → strafe. No rotation.
- `--mono --x` — forward/backward only (Y axis)
- `--mono --y` — strafe left/right only (X axis)

**`--fpm`** — First-person movement with strafe. Uses reels-style forward + rotation, plus strafe detection: one tread still + other moving → strafe. Both same direction → forward + rotation. Both opposite → rotation only.

**`--stepper`** — Bipedal stepping simulation. Forward = max-magnitude tread velocity (not averaged). When one tread is still and other moves, body moves at stepping velocity.

## Flags

| Flag | Effect |
|---|---|
| `--demo` | Both devices active + runtime mute via A/B keys. Verbose ON by default. |
| `--interception` | Use Interception driver (blocks games from seeing tread mice). Requires admin. |
| `--rawinput` | Force RawInput mode (override auto-detect). |
| `--virtual_device <name>` | Virtual device: xbox360, xbox_series, ds4, steam, generic |
| `--x` | With `--mono` only: forward/backward only (Y axis) |
| `--y` | With `--mono` only: strafe left/right only (X axis) |
| `--left <i>` | Pre-select Device A index (skip picker) |
| `--right <i>` | Pre-select Device B index (skip picker) |
| `--a_sens <v>` | Device A (left tread) sensitivity (default 1.0) |
| `--b_sens <v>` | Device B (right tread) sensitivity (default 1.0) |
| `--sens <v>` | Master sensitivity multiplier (default 1.0) |
| `--list` | List mice and exit |
| `--help` | Show help |

## Running

### Basic (RawInput mode, no admin)

```bat
build\TreadVR.exe --reels --left 0 --right 1
```

Lists all mice, lets you pick Device A and B (or use `--left`/`--right` to skip picker), creates virtual controller, runs at 250 Hz.

### With virtual device selection

```bat
build\TreadVR.exe --reels --left 0 --right 1 --virtual_device ds4
```

Creates a DualShock 4 virtual controller instead of Xbox 360. Use `xbox_series` for Xbox Series S/X.

### With Interception (game isolation, requires admin)

```bat
build\TreadVR.exe --reels --left 0 --right 1 --interception
```

Triggers UAC prompt, relaunches as admin, starts Interception pump. Tread mice events are captured at kernel level — games cannot see them.

### Demo mode (single-mouse testing)

```bat
build\TreadVR.exe --demo --reels --left 0
```

Both devices active by default. Press `A` or `B` to mute/unmute individual devices. Press `Tab` to switch stats display.

## Live controls

| Key | Mode | Action |
|---|---|---|
| `ESC` | any | Quit |
| `A` | demo | Toggle Device A mute (muted = 0 input) |
| `B` | demo | Toggle Device B mute |
| `Tab` | demo | Switch stats display A↔B |
| `S` | any | Adjust sensitivity live (sub-prompt) |
| `L` | any | Toggle mouse hide via HidHide (sub-prompt) |
| `H` | any | Launch configure_hidhide.exe in new window |
| `I` | any | Toggle between Interception and RawInput |
| `R` | any | Reset kinematics/smoothing state |
| `V` | any | Toggle verbose per-frame logging |

## Configuration

All tunables are in `include/config.h`. Edit, recompile, re-run.

| Constant | Default | Meaning |
|---|---|---|
| `TREAD_GAIN` | 0.020 | Mouse dx → velocity multiplier (tuned for regular non-gaming mice) |
| `TREAD_DEADZONE` | 0.05 | Below this → 0 (kills idle noise) |
| `TREAD_IDLE_THRESHOLD` | 0.03 | Below this → emit 0 to ViGEm (lets VR controllers take over) |
| `TREAD_SMOOTH_TAU` | 0.03s | Smoothing time constant — release (deceleration) phase |
| `TREAD_SMOOTH_ATTACK_TAU` | 0.005s | Smoothing time constant — attack (acceleration) phase. Very fast so full-speed is reached instantly (fixes auto-sprint). |
| `TREAD_CURVE_EXP` | 1.0 | Response curve exponent (1.0 = linear) |
| `TREAD_SENS_LEFT` | 1.0 | Per-tread sensitivity for left tread (Device A) |
| `TREAD_SENS_RIGHT` | 1.0 | Per-tread sensitivity for right tread (Device B) |
| `TREAD_SENSITIVITY_MASTER` | 1.0 | Master sensitivity multiplier (all modes) |
| `KINE_LINEAR_GAIN` | 0.5 | `(vL + vR) * gain` |
| `KINE_ANGULAR_GAIN` | 0.5 | `(vR - vL) * gain` |
| `LOOP_HZ` | 250 | Main loop frequency |

## SteamVR setup

1. Start TreadVR
2. Open SteamVR → Settings → Controllers → Manage Controller Bindings
3. Select your VR game
4. Bind the virtual Xbox controller's ThumbLY → Move/Locomotion
5. Bind ThumbRX → Turn/Snap Turn
6. Bind ThumbLX → Strafe (for FPM/MONO modes)

See `docs/STEAMVR_SETUP.md` for detailed per-game instructions.

## Troubleshooting

### "ViGEmClient SDK not found" during build

Build ViGEmClient from source (see Prerequisites section 2). Set `VIGEM_CLIENT_SDK` env var. The header is `ViGEmClient.h`, not `Client.h`.

### "vigem_connect failed" at runtime

ViGEmBus driver not installed. Run `install_vigem.bat`.

### Virtual controller appears but game doesn't respond

Restart SteamVR. SteamVR only scans for new controllers on startup.

### Game camera moves from tread mice

Use Interception mode: `--interception` flag (requires admin) or press `I` at runtime.

### Only 1 mouse detected

Make sure both mice are physically plugged in. Some mice share a USB receiver — you cannot get independent streams from two mice on the same receiver.

### Sticks drift when treads are still

Increase `TREAD_DEADZONE` in `config.h` (try 0.08).

### Can't reach full joystick deflection (auto-sprint doesn't trigger)

The asymmetric smoothing should handle this (attack tau = 0.005s). If still not reaching full speed, decrease `TREAD_SMOOTH_ATTACK_TAU` in `config.h` (try 0.002).

### Movement feels laggy

Decrease `TREAD_SMOOTH_TAU` (try 0.02). Or increase `LOOP_HZ` to 500.

### Movement feels twitchy

Increase `TREAD_SMOOTH_TAU` (try 0.10). Or decrease `TREAD_GAIN`.

### DS4 right stick shows as Z/Rz in joy.cpl

This is normal Windows behavior for DS4 controllers. DS4 maps right stick to Z/Rz axes (rotation), not Rx/Ry like Xbox. Games with native DS4 support read these correctly.

### Gaming mouse also gets blocked by Interception

Interception now uses device-number mapping to distinguish physical devices with the same VID/PID. The first device that sends events and matches a selected tread mouse gets captured. Any other device with the same VID/PID passes through normally. If both mice are identical models, make sure to wiggle the tread mouse first so it gets claimed before the gaming mouse.

## License

This project is provided as-is for personal use. ViGEmBus, HidHide, and Interception have their own licenses — review them at their respective GitHub repositories.
