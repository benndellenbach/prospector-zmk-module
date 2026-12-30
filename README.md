# Tandem ZMK module

The keyboard side of **Tandem for ZMK**, an Android app that shows a ZMK keyboard's live layer, modifiers, connection and batteries, and can type, move the mouse and switch computers through it. It is a fork of [t-ogura/prospector-zmk-module](https://github.com/t-ogura/prospector-zmk-module) (MIT), from v2.2.3. Everything below the line is the upstream README, kept as it is; its scanner display code is still here but not used by Tandem.

The broadcast format is the same as upstream, so Prospector scanners keep working. For ZMK main (Zephyr 4.1, checked against 4de3133).

## What Tandem adds

| Part | What it does | Turn it on with |
|---|---|---|
| Broadcast (`src/status_advertisement.c`) | Says which output is selected; quick updates for layers, modifiers and Caps Word; a dropped half is sent as 0; starts over by itself when nothing went out for 30 s | `CONFIG_ZMK_STATUS_ADVERTISEMENT` |
| Own advertising set | Phones never show an old layer from a cached scan response | `CONFIG_ZMK_STATUS_ADV_OWN_SET` (on with `CONFIG_BT_EXT_ADV`) |
| Remote (`src/tandem_remote.c`) | Keys, mouse, profile and output switching from a paired phone, and what this firmware can do | `CONFIG_TANDEM_REMOTE_INPUT` |
| Edit more (`src/edit_more.c`) | Combos and knob turns changed live in the same ZMK Studio session as the keys: a turn is position `0x400 + 2 x knob + way` of its layer (0 clockwise, 1 the other way), a combo `0x800 + its number` on layer 0, `&none` switches it off. Saved, discarded and reset with the keys. The wheel moves whole steps at once per click of the knob: its value / 10, at least one. Test: `tests/edit_more/run.sh` | `CONFIG_TANDEM_EDIT_MORE` |
| Editing beside typing (`src/studio_guest*.c`) | The phone reads and changes keys over Bluetooth while the keyboard goes on typing to the computer. Asked for with command `6, 1` of the remote service, ended with `6, 0`, when the phone leaves or after 150 s without a word. Test, in a simulated Bluetooth: `tests/studio_guest/run.sh` | `CONFIG_TANDEM_STUDIO_GUEST` |
| Two systems in one profile (`src/two_systems.c`) | Every profile can hold a dual boot computer with both systems paired: the second one with a Bluetooth address of its own, paired from Tandem or with a key. Whichever runs connects by itself. Paired with a key: `zmk,behavior-tandem-reset`, action 2. Test, in a simulated Bluetooth: `tests/two_systems/run.sh` | `CONFIG_TANDEM_TWO_SYSTEMS` |
| Phone slot (`src/phone_slot.c`) | The last Bluetooth profile is kept for the phone and paired from the app | `CONFIG_TANDEM_PHONE_SLOT` |
| Split repair (`src/split_repair.c`) | A half and a central whose pairings no longer match pair again by themselves | `CONFIG_TANDEM_SPLIT_REPAIR` (default on) |
| Yield (`src/solo_yield.c`) | With zmk-dual-mode: a dongle left plugged in lets the halves go while the left half runs alone | `CONFIG_TANDEM_YIELD_TO_SOLO` |
| `&tandem_reset` | Action 0 restarts the broadcast, action 1 resets the part that runs the keyboard | |

Caps Word on or off comes from `src/behaviors/tandem_caps_word.c`, ZMK's own behavior plus an event, built in its place.

## Using it

Pin a commit in your keyboard's `config/west.yml`:

```yaml
manifest:
  remotes:
    - name: tandem
      url-base: https://github.com/benndellenbach
  projects:
    - name: prospector-zmk-module
      remote: tandem
      revision: <commit>
      path: modules/prospector-zmk-module
```

Then one line in the keyboard's `.conf`. The file may be shared by both halves; on a half that is not the central it does nothing:

```
CONFIG_TANDEM=y
```

It turns on the broadcast, Remote, the phone slot and editing (ZMK Studio, when the keyboard has a physical layout). Two systems is separate: `CONFIG_TANDEM_TWO_SYSTEMS=y`. Studio's lock stays: a paired phone that asks to edit is let in for as long as it edits, computers still unlock as usual.

Every `CONFIG_ZMK_STATUS_ADV_...` option stays as in the upstream instructions and can be set next to it. Only the split central (or the dongle) broadcasts. Raise the version in `include/zmk/status_advertisement.h` with every release: the app shows it.

---

# Prospector ZMK Module

ZMK module for Prospector status display devices.

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)
[![ZMK Compatible](https://img.shields.io/badge/ZMK-compatible-blue)](https://zmk.dev/)
[![Version](https://img.shields.io/badge/version-v2.2.3-green)](https://github.com/t-ogura/zmk-config-prospector/releases)

## Overview

Prospector is a non-intrusive BLE status display for ZMK keyboards. It monitors keyboard status via BLE Advertisement without consuming a BLE connection slot — your keyboard keeps full 5-device connectivity.

- **BLE Advertisement protocol** for keyboard status broadcasting
- **Scanner mode display** with LVGL widgets (240×280 ST7789V)
- **Multi-keyboard monitoring** (up to 3 keyboards simultaneously)
- **Touch / Non-touch modes** (swipe navigation + settings, or display-only)

## Keyboard-Side Configuration

Add to your keyboard's `west.yml`:

```yaml
- name: prospector-zmk-module
  remote: prospector  # url-base: https://github.com/t-ogura
  revision: v2.2.3
  path: modules/prospector-zmk-module
```

Add to your keyboard's `.conf` file:

```conf
# Required
CONFIG_ZMK_STATUS_ADVERTISEMENT=y
CONFIG_ZMK_STATUS_ADV_KEYBOARD_NAME="MyKeyboard"

# Split keyboards: only the CENTRAL build broadcasts status (it is the
# side that knows the layer, active profile and the other half's battery),
# so make sure these settings are in effect for whichever build is your
# central. If you use a dongle, the dongle IS the central - put them in
# its config. A peripheral build with them enabled just stays silent, so
# a single .conf shared by both halves is fine.

# Optional: Channel pairing (0=broadcast to all scanners)
CONFIG_PROSPECTOR_CHANNEL=0

# Optional: Activity-based intervals (enabled by default)
CONFIG_ZMK_STATUS_ADV_ACTIVITY_BASED=y
CONFIG_ZMK_STATUS_ADV_ACTIVE_INTERVAL_MS=1000
CONFIG_ZMK_STATUS_ADV_IDLE_INTERVAL_MS=30000
CONFIG_ZMK_STATUS_ADV_ACTIVITY_TIMEOUT_MS=5000

# Split keyboard: specify central side (default: RIGHT)
# "LEFT" / "RIGHT": central is that keyboard half
# "AUX": central is neither half (e.g. trackball unit as central);
#        both halves are peripherals and the central's battery is
#        shown in the Aux1 slot
CONFIG_ZMK_STATUS_ADV_CENTRAL_SIDE="LEFT"

# Split keyboard: peripheral slot mapping (for 3+ device setups)
# CONFIG_ZMK_STATUS_ADV_HALF_PERIPHERAL=1
# CONFIG_ZMK_STATUS_ADV_AUX1_PERIPHERAL=0

# CENTRAL_SIDE="AUX" only: which peripheral index is each keyboard half
# CONFIG_ZMK_STATUS_ADV_LEFT_PERIPHERAL=0
# CONFIG_ZMK_STATUS_ADV_RIGHT_PERIPHERAL=1
# CENTRAL_SIDE="AUX" only: an AUX central has BOTH halves as peripherals,
# so raise the expected count from its default of 1 (see Kconfig help):
# CONFIG_PROSPECTOR_EXPECTED_PERIPHERAL_COUNT=2
```

### Compatibility

- **ZMK main** (Zephyr 4.x): Fully supported
- **ZMK 0.3** (Zephyr 3.5): Keyboard-side supported via compatibility macros
- Scanner requires ZMK main

## Changes in v2.2.0 (from v2.1.0)

### Bug Fixes
- **Keyboard ID collision**: Use hardware-unique ID (HWINFO) instead of name hash
- **Scanner freeze**: Restored mutex + work handler architecture with lock-free ring buffer for BT RX path
- **Kconfig FADE_STEPS duplicate**: Removed duplicate definition
- **MIPI_DBI Kconfig type**: Added missing type specification
- **I2C0 overlay conflict**: Moved to shield-level to prevent unintended activation

### New Features
- **NVS settings persistence**: Channel filter, brightness, layout settings survive reboot
- **Operator / Radii / Field layouts**: 3 new display layouts
- **CONFIG_PROSPECTOR_DEFAULT_LAYOUT**: Select startup layout via Kconfig (non-touch mode support)
- **3-battery bar display**: Operator layout auto-switches from arc to bar when 3+ peripherals
- **Layer name 4 chars**: Increased from 3 to 4 characters
- **Version protocol**: Module version embedded in BLE advertisement (displayed on scanner Quick Actions screen)
- **Boot burst**: Keyboard sends burst on startup for immediate scanner detection

### BLE Advertisement Improvements
- **Hybrid 3-mode ADV**: Piggyback on ZMK's ADV (when ZMK is advertising) / Own non-connectable ADV (when profile connected) / Connectable proxy ADV (when profile not connected, enables PC reconnection)
- **Scannable ADV**: Own ADV mode is scannable so scanner can receive keyboard name
- **KEYBOARD_NAME override**: Optional BLE device name override via config
- **Activity-based intervals**: High frequency during typing, low frequency when idle
- **Burst on events**: Layer, modifier, and profile changes trigger burst (5×15ms) for reliable delivery
- **Name-in-AD**: Periodic keyboard name broadcast in advertisement data (not just scan response)

### Scanner Improvements
- **Name display fixes**: Stuck name, flicker, and same-name collision resolved
- **High-priority change detection**: Layer/modifier/profile changes trigger immediate display update; WPM/battery updates at 1Hz
- **Channel filter**: Keyboard list filtering by channel number
- **Display refresh**: Proper redraw after screen transitions
- **Version display**: Quick Actions screen shows scanner and keyboard firmware versions

### Build Compatibility
- **Zephyr 3.5 / 4.x dual support**: SYS_INIT compatibility macros for keyboard-side code
- **LVGL 9**: Compatible (LVGL 8 API compatibility layer)
- **GitHub Actions**: Board name updated to `xiao_ble/nrf52840/zmk` for ZMK board variant

### Known Limitations
- Keyboards running v2.1.0 or earlier firmware are recognized by the v2.2.0 scanner, but profile switching may cause duplicate entries. Update keyboard firmware to v2.2.0 for full compatibility.
- Scanner firmware requires ZMK main (Zephyr 4.x). Keyboard firmware supports both ZMK 0.3 and main.

## Scanner Setup

**For complete scanner setup instructions**: [zmk-config-prospector](https://github.com/t-ogura/zmk-config-prospector)

The scanner is a standalone display device built with the `prospector_scanner` shield. It is referenced via `west.yml` in the config repository.

## Attribution

Based on the original Prospector project:
- **Hardware concept**: [prospector](https://github.com/carrefinho/prospector) by carrefinho
- **Original firmware**: [prospector-zmk-module](https://github.com/carrefinho/prospector-zmk-module)

UI design inspired by [YADS](https://github.com/janpfischer/zmk-dongle-screen).
Display layouts (Operator, Radii, Field) inspired by [carrefinho/prospector-zmk-module](https://github.com/carrefinho/prospector-zmk-module).

## License

MIT License - see [LICENSE](LICENSE) file.
