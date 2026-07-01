# HidHide Setup Guide — Per-Device Mouse Isolation

This guide explains how to use **HidHide** to hide tread mice from games and other applications, while still letting TreadVR read them. This is the proper solution for "game ignores locked mouse" — it works at the kernel level, so games using RawInput can't see the hidden mice.

## Why HidHide?

Games (especially FPS/VR games) read mice via RawInput, which bypasses the Windows cursor entirely. Cursor locking (ClipCursor, low-level hooks) can't prevent this — the game still sees the tread mice and moves the camera.

**HidHide** is a kernel-mode HID filter driver that sits between the HID class driver and user-mode applications. It can:
- **Hide specific HID devices** from ALL applications
- **Whitelist specific applications** (by exe path) that ARE allowed to see hidden devices

This means tread mice become invisible to everything (games, desktop, SteamVR) except TreadVR.exe — which is exactly what we need.

## Architecture

```
┌─────────────┐    RawInput (whitelisted)    ┌──────────┐
│ Tread Mouse │ ────────────────────────────▶│ TreadVR  │
│     #2      │                              │ daemon   │
└─────────────┘                              └────┬─────┘
       │                                          │ ViGEm Xbox
       │ HidHide kernel filter                   ▼
       │ (hides from all EXCEPT TreadVR)    ┌──────────┐
       │                                    │  Virtual │
       │  ┌─────────────────────────┐      │  Xbox360 │
       └─▶│ Game / Desktop / etc.   │◀─────│  control │
          │ CANNOT see tread mice   │      └──────────┘
          └─────────────────────────┘
                  
┌─────────────┐
│ Main Mouse  │  (untouched, HidHide doesn't filter it)
│    #1       │
└─────────────┘
```

## Step 1: Install HidHide driver (one-time, requires reboot)

```bat
install_hidhide.bat
```

This downloads the latest HidHide MSI from Nefarius GitHub and runs it. After installation, **reboot** — the kernel driver needs a reboot to load.

After reboot, verify:
```bat
build\configure_hidhide.exe status
```
Should print: `HidHide driver: INSTALLED and RUNNING`

## Step 2: Build the configure_hidhide tool

```bat
cd tools
build_configure_hidhide.bat
cd ..
```

This produces `build\configure_hidhide.exe`.

## Step 3: Get your tread mice instance IDs

```bat
build\TreadVR.exe --list
```

Output looks like:
```
[1/4] Enumerating mouse devices...
  [0] VID_0C45 PID_8016  USB Optical Mouse
        HID: \\?\HID#VID_0C45&PID_8016#6&2c3b4d5e&0&0000#{378de44c-56ef-11d1-bc8c-00a04fc33000}
  [1] VID_09DA PID_3483  A4Tech Mouse
        HID: \\?\HID#VID_09DA&PID_3483#6&3d4c5e6f&0&0000#{378de44c-56ef-11d1-bc8c-00a04fc33000}
```

The HID path contains the **Device Instance ID** — the part after `\\?\` and before the `#{...}` GUID. For device [0] above, it's:
```
HID#VID_0C45&PID_8016#6&2c3b4d5e&0&0000
```

Convert `#` to `\` and you get the instance ID HidHide expects:
```
HID\VID_0C45&PID_8016\6&2c3b4d5e&0&0000
```

## Step 4: Hide the tread mice

For each tread mouse you want to hide:

```bat
build\configure_hidhide.exe hide "HID\VID_0C45&PID_8016\6&2c3b4d5e&0&0000"
build\configure_hidhide.exe hide "HID\VID_09DA&PID_3483\6&3d4c5e6f&0&0000"
```

**Important:** Do NOT hide your main PC mouse — only the tread mice.

## Step 5: Whitelist TreadVR.exe

TreadVR needs to still see the hidden mice. Add it to the whitelist:

```bat
build\configure_hidhide.exe whitelist "C:\Users\YourName\Desktop\TreadVR\build\TreadVR.exe"
```

Use the full absolute path to your built `TreadVR.exe`.

## Step 6: Verify

```bat
build\configure_hidhide.exe list
```

Should show:
```
Hidden devices (blacklist):
  HID\VID_0C45&PID_8016\6&2c3b4d5e&0&0000
  HID\VID_09DA&PID_3483\6&3d4c5e6f&0&0000

Whitelisted apps:
  C:\Users\YourName\Desktop\TreadVR\build\TreadVR.exe
```

## Step 7: Run TreadVR

```bat
build\TreadVR.exe --reels --left 0 --right 1
```

TreadVR will:
- Detect that Device A and B are hidden via HidHide (prints a notice)
- Verify TreadVR.exe is in the whitelist (prints a warning if not)
- Read the tread mice via RawInput normally (because it's whitelisted)
- Feed the virtual Xbox controller → game sees only the Xbox controller

The game will NOT see the tread mice at all — they're hidden at the kernel level.

## Managing HidHide from TreadVR

While TreadVR is running, press **`H`** to launch `configure_hidhide.exe list` in a new console window. From there you can run any `configure_hidhide` command (hide, unhide, whitelist, etc.) without leaving TreadVR.

## Restoring normal mouse behavior

If you want to undo the hiding (e.g., for troubleshooting, or to use a tread mouse as a regular mouse again):

```bat
build\configure_hidhide.exe unhide-all
```

This removes all devices from the blacklist. Your mice work normally again.

To remove TreadVR from the whitelist:
```bat
build\configure_hidhide.exe unwhitelist "C:\path\to\TreadVR.exe"
```

To clear the entire whitelist:
```bat
build\configure_hidhide.exe whitelist-clear
```

## Troubleshooting

### "HidHide driver not installed"

Run `install_hidhide.bat`, then reboot. Verify with `configure_hidhide.exe status`.

### TreadVR can't see a hidden mouse

You hid the mouse but didn't whitelist TreadVR.exe. Run:
```bat
build\configure_hidhide.exe whitelist "C:\full\path\to\TreadVR.exe"
```

**The path must match exactly** — if you move TreadVR.exe, you need to update the whitelist.

### Game still sees the tread mouse

Verify the hide actually worked:
```bat
build\configure_hidhide.exe list
```

Make sure the device instance ID is correct. The ID is case-insensitive but must match exactly otherwise. Get it from `TreadVR.exe --list` (the HID: line).

### Main PC mouse stopped working

You accidentally hid it. Run `configure_hidhide.exe unhide-all` to restore all mice, then re-hide only the tread mice.

### Want to fully uninstall HidHide

Settings → Apps → Installed apps → HidHide → Uninstall. Reboot after.

## How TreadVR detects HidHide state

On startup, TreadVR queries HidHide's blacklist and whitelist:
- For each enumerated mouse, checks if its instance ID is in the blacklist → prints "Device X is hidden via HidHide"
- Checks if TreadVR.exe is in the whitelist → if a hidden device is selected but TreadVR isn't whitelisted, prints a warning with the exact command to fix it

This is informational only — TreadVR doesn't auto-hide or auto-whitelist. You configure HidHide once, then TreadVR just works.

## Security note

HidHide is a signed, WHQL-certified kernel driver from Nefarius Software Solutions. It's the same driver used by DS4Windows (the popular DualShock 4 tool) and has millions of installations. It's safe to install and use.

The blacklist/whitelist is stored in the registry under `HKLM\SOFTWARE\Nefarius\HidHide` and persists across reboots. No service runs in the background — the kernel driver handles everything.
