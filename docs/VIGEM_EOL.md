# ViGEmBus End-of-Life Status — Read This First

ViGEmBus is **archived software**. This document explains what that means for your TreadVR project, what the actual risks are, and what mitigations are in place.

## What happened

In May 2023, a trademark conflict was discovered between Nefarius Software Solutions e.U. (the author of ViGEmBus) and ViGEM GmbH (an unrelated Austrian company). The two parties reached a legal agreement that required Nefarius to retire the "ViGEm" name entirely.

As a result, **as of December 2023**:

- The ViGEmBus driver and ViGEmClient SDK repositories are archived (read-only)
- The domain `vigem.org` was transferred out of Nefarius's control on December 26, 2023
- No new releases, no bug fixes, no security patches will ever be published for ViGEmBus
- The official successor, **VirtualPad**, is a commercial B2B product not available to individual developers

Source: https://docs.nefarius.at/projects/ViGEm/End-of-Life

## The actual security risk (and why v1.22.0 doesn't have it)

Older ViGEmBus versions shipped with an **auto-updater service** that periodically contacted `vigem.org` to check for new versions. After December 26, 2023, that domain is no longer controlled by Nefarius — meaning whoever owns it now could log the public IP addresses of every machine running the updater.

**This does not affect the driver itself.** The driver doesn't make network calls. Only the updater service does.

The last ViGEmBus release, **v1.22.0 (November 2023)**, **removed the updater entirely**. If you install v1.22.0 fresh, there is no updater service to leak anything. The `install_vigem.bat` script in this project downloads v1.22.0 specifically.

If you have an older ViGEmBus install from before November 2023, you have two options:

1. **Uninstall the old version, install v1.22.0** (cleanest)
2. **Run Legacinator** to disable the old updater service: https://github.com/nefarius/Legacinator/releases

`install_vigem.bat` handles both cases — it detects any leftover updater service and disables it as defense-in-depth, even after a fresh v1.22.0 install.

## Why TreadVR still uses ViGEmBus despite the EOL

Honest assessment of the alternatives as of 2026:

| Option | Status | Verdict for this project |
|---|---|---|
| ViGEmBus v1.22.0 | Archived, but works on Win10/11 | Used — risk is contained |
| VirtualPad | Commercial, B2B only | Not available |
| vJoy + x360ce | Both maintained | Two layers of config, worse compatibility |
| Interception | Last release 2017, anti-cheat risk | Loses analog values |
| RP2040 hardware HID | Forever — built into Windows | Future path (see "Migration" below) |

ViGEmBus remains the most compatible, lowest-friction option for software-only virtual gamepad emulation on Windows. The driver is signed, stable, and supported by every Windows version from 7 through 11. The only failure mode is "no future patches" — and a driver that hasn't needed patches in 2.5 years is unlikely to need them now.

## What "archived" means in practice

| Concern | Reality |
|---|---|
| Will it stop working on my current PC? | No. Signed kernel drivers don't expire. |
| Will Windows Update break it? | Unlikely. Microsoft maintains backward compatibility for signed drivers aggressively. |
| Will a Windows 12 upgrade break it? | Unknown — no Windows 12 yet. Probably fine, but not guaranteed. |
| Is it malware? | No. Source is on GitHub, driver is WHQL-signed, behavior is well-documented. |
| Can I still download it? | Yes — GitHub releases for archived repos remain available indefinitely. |
| Can I get support? | No. Issues are disabled on the archived repo. The Nefarius Discord still has community help. |
| Will antivirus flag it? | Some AVs flag any kernel driver install. This is true of all virtual gamepad solutions, not specific to ViGEmBus. |

## Migration path: when and how to leave ViGEm behind

TreadVR's ViGEm dependency is isolated to **one file**: `src/vigem_output.c` (~80 lines). The interface is:

```c
int  vigem_init(void);
void vigem_emit(float linear, float angular);
void vigem_shutdown(void);
```

To migrate to any alternative output method, you only need to re-implement those three functions. The rest of the project — `mouse_input.c`, `kinematics.c`, `main.c` — is unchanged.

### Triggers for migration

Migrate when **any** of these become true:

1. You upgrade to a Windows version where ViGEmBus v1.22.0 no longer loads
2. A SteamVR update stops recognizing the virtual Xbox 360 controller
3. You want to ship this project to other people without asking them to install archived software
4. You're tired of explaining "yes it's archived but it still works" to anyone who sees ViGEm in your dependency list

### Recommended migration target: RP2040 hardware HID

A $5 Raspberry Pi Pico presents itself to Windows as a real Xbox 360 controller via USB. No driver installation, no archived software, no security concerns. Windows has built-in XInput drivers for Xbox 360 controllers since Windows 7 — they will never be deprecated.

The migration involves:

1. Port `kinematics.c` to C++ on the RP2040 (nearly verbatim — same math)
2. Replace mouse-input reading with rotary-encoder reading
3. Replace `vigem_emit()` with a TinyUSB Xbox HID report call
4. Delete `mouse_input.c`, `vigem_output.c`, the entire PC daemon, and the ViGEmBus install

The PC goes from running a 250 Hz daemon to running nothing. SteamVR sees a normal Xbox controller plug in via USB.

This is the long-term home for the project. ViGEmBus is the bridge to get there.

## If ViGEmBus breaks before you migrate

Temporary software-only fallbacks, in order of preference:

1. **vJoy + x360ce** — install vJoy from SourceForge, install x360ce, configure both. TreadVR's `vigem_output.c` gets rewritten to call vJoy's API instead. ~2 hours of work.

2. **SendInput keyboard (WASD)** — last resort. Loses analog speed control. Rewriting `vigem_output.c` to send `W`/`S`/`A`/`D` keypresses via SendInput is ~30 lines, but the experience is significantly worse.

3. **Stop using the project until RP2040 firmware is ready** — if you're going to migrate anyway, sometimes the right move is to just do that.

## Summary

- ViGEmBus is archived. This is a known, accepted condition.
- v1.22.0 (the version `install_vigem.bat` installs) has no updater, so no security risk.
- The driver works on all current Windows versions and is signed.
- The dependency is isolated to one file (`vigem_output.c`), making future migration cheap.
- The long-term path is RP2040 hardware, which eliminates the dependency entirely.

If you are uncomfortable with archived dependencies even after reading this, do not use TreadVR as-is. Wait for the RP2040 firmware version, or implement the vJoy fallback yourself.
