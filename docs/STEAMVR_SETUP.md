# SteamVR Setup — Binding TreadVR to Locomotion

Once `TreadVR.exe` is running, SteamVR sees a virtual Xbox 360 controller. You need to tell SteamVR what to do with it. This is a per-game setup — each game has its own binding profile.

## Step 1 — Verify the controller appears in SteamVR

1. Start SteamVR
2. Open SteamVR Settings → Controllers
3. Click "Manage Controller Bindings"
4. You should see "Xbox 360 Controller" (or "TreadVR" if you customized the VID/PID) listed under connected devices

If you don't see it:
- Restart SteamVR (it only scans for new controllers on startup)
- Verify the daemon is running and `joy.cpl` shows the virtual controller
- Confirm ViGEmBus v1.22.0 is installed (run `install_vigem.bat` if unsure)

## Step 2 — Pick the game

In the "Manage Controller Bindings" dialog:
1. Click the dropdown at the top
2. Select the VR game you want to configure (e.g., "Half-Life: Alyx", "Boneworks", "Pavlov VR")
3. Click "Edit Binding"

If your game isn't listed, it doesn't have a SteamVR binding UI — it uses in-game controller settings instead. See "Legacy games" below.

## Step 3 — Bind the axes

You're mapping two axes from TreadVR:

| TreadVR axis | Xbox button | Bind to |
|---|---|---|
| Linear (forward/back) | Left Stick Y | Locomotion / Move / Walk |
| Angular (turn left/right) | Right Stick X | Turn / Snap Turn / Rotate |

### In the binding editor:

1. Find the "Move" or "Locomotion" action (the exact name varies by game)
2. Click the "+" to add a binding source
3. Select "Xbox 360 Controller" → "Joystick Left" → "Y Axis"
4. Repeat for "Turn" / "Snap Turn" action → "Joystick Right" → "X Axis"

### Common game-specific names:

| Game | Move action | Turn action |
|---|---|---|
| Half-Life: Alyx | "Move" | "Turn" (set to Smooth or Snap) |
| Boneworks | "Movement" | "Rotation" |
| Walking Dead: S&S | "Move" | "Snap Turn" |
| Pavlov VR | "Movement" | "Rotation" |
| Phasmophobia | "Move" | "Snap Turn" |
| Skyrim VR | "Move" | "Turn" |
| Fallout 4 VR | "Move" | "Look" |
| Walkabout Mini Golf | "Locomotion" | (none — game is teleport-only) |

## Step 4 — Coexistence with VR controllers

The default behavior in most SteamVR games is to **sum** inputs from multiple controllers bound to the same action. This means:

- Player pushes VR controller stick forward +0.5
- Treads are spinning forward +0.4
- Game sees: clamp(+0.5 + +0.4) = +0.9 → avatar moves forward at 90% speed

This is usually what you want. The VR controller adds to the tread input, and either can drive the avatar independently.

If a game uses "last active wins" semantics (Half-Life: Alyx does this), the treads will dominate because they update at 250 Hz while the VR controller updates at 90 Hz. To fix this:

- The TreadVR daemon already applies an idle threshold (default 0.10) — when treads are still, it emits zero, which SteamVR treats as "no input this frame" and the VR controller regains control
- If you want the VR controller to always win, bind only the VR controller to locomotion and unbind TreadVR
- If you want TreadVR to always win, bind only TreadVR and unbind the VR controller

## Step 5 — Test and tune

1. Start the game
2. Spin both mice forward → avatar walks forward
3. Spin left mouse backward, right forward → avatar rotates right
4. Spin one forward, one idle → avatar curves toward the idle side
5. Stop spinning → avatar stops (after smoothing settles, ~0.3s)

If movement feels wrong, edit `include/config.h`:

| Symptom | Fix |
|---|---|
| Too fast | Decrease `TREAD_GAIN` |
| Too slow | Increase `TREAD_GAIN` |
| Drifts when idle | Increase `TREAD_DEADZONE` |
| Twitchy | Increase `TREAD_SMOOTH_TAU` |
| Laggy | Decrease `TREAD_SMOOTH_TAU` |
| Turns too fast vs walking | Decrease `OUTPUT_ANGULAR_GAIN` or `KINE_ANGULAR_GAIN` |
| Walking too fast vs turning | Decrease `OUTPUT_LINEAR_GAIN` or `KINE_LINEAR_GAIN` |
| VR controller can't override treads | Increase `TREAD_IDLE_THRESHOLD` |

Recompile with `build.bat` after each change.

## Legacy games (no SteamVR binding UI)

Some VR games don't expose the SteamVR binding system — they read Xbox controller input directly via XInput. For these:

1. The game's own settings menu will have "Controller" or "Gamepad" options
2. Set "Movement" to "Left Stick"
3. Set "Look/Turn" to "Right Stick"
4. The TreadVR virtual Xbox controller will work with no further configuration

Examples:
- VTOL VR (in-game controller settings)
- Jet Island (in-game controller settings)
- Most Unity VR games with built-in controller support

## Per-game profiles (optional)

If you find yourself wanting different gains for different games (e.g., fast for Pavlov, slow for Alyx):

1. Add a config loader to `main.c` that reads `TreadVR.ini` on startup
2. Watch for SteamVR's current app change via `vr::VRApplications()->GetCurrentApplicationProcessId()`
3. Reload config when the app changes

This is left as an exercise — the static `config.h` approach covers 90% of users.

## Troubleshooting bindings

**"TreadVR controller not showing in binding UI"**
- Restart SteamVR
- Verify `joy.cpl` shows the controller
- Check that ViGEmBus driver is installed (Device Manager → System devices)

**"Axis is inverted"**
- In the binding UI, click the axis and select "Invert"
- Or change the sign in `kinematics.c`: `out.linear = -(vL_c + vR_c) * ...`

**"Only one tread responds"**
- Run `TreadVR.exe --list` to verify both mice are detected
- Press `S` while running to swap assignment (you may have left/right reversed)

**"Movement is choppy"**
- Increase `LOOP_HZ` to 500 in `config.h`
- Check CPU usage — if a core is pegged, the daemon isn't keeping up
- Disable SteamVR's async reprojection while testing (Settings → Video → Motion Smoothing off)
