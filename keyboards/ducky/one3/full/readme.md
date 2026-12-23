# Ducky One 3 RGB full-size (experimental)

**Emulator tested only. No physical full-size board has been tested.**
This target is for the wired 108-key ANSI RGB model. The firmware can
erase factory settings and rewrite CONFIG on first boot. Verify the MCU,
partition layout and recovery method on your board before flashing.
The [One 3 SF](../sf/) uses different wiring and a different loader request.

## Build

Use the pinned ChibiOS-Contrib submodule and the Arm GNU toolchain.

```sh
pqmk compile -kb ducky/one3/full -km default
pqmk compile -kb ducky/one3/full -km superlumi
```

Both keymaps use the provisional USB ID `445b:083c` (DKON2108ST).
The default build omits raw HID. Both builds use the
shared GPIO scanner and PDMA driver. Eight 1 ms row slots give a nominal
125 Hz refresh. The driver handles 114 RGB Matrix channels plus separate
Num Lock, Caps Lock, Scroll Lock and Windows lock indicators.

The combined build adds VIA and SuperLumi. Load the
[VIA V3 definition](../../../../docs/keyboard_files/ducky/one3full-via.json)
in VIA's Design tab. Four layers use 1,024 bytes of the 1,280-byte logical
EEPROM. Hold Fn and tap Delete to confirm a script upload. Save the script
explicitly to restore it at startup.

The initial combined build leaves 328 bytes of heap after reserving the
thread and interrupt stacks. Check the linker map when adding features.
Stack usage and LED timing still need measurement on hardware.

**Private testing only.** Replace the provisional USB ID in both the
firmware and VIA definition before distribution. Programs with raw HID access can
remap keys. Direct raw HID bootloader requests are disabled by default.

With lighting enabled, upload and save the example script using

```sh
pqmk superlumi-upload --legacy --device 445b:083c --save quantum/superlumi/examples/chomper.slumi
```

## Controls

| Shortcut | Action |
| --- | --- |
| Fn + Esc | Request Ducky LDROM |
| Fn + Left Win | Toggle Windows key lock |
| Fn + Insert / Delete | Toggle lighting / decrease effect speed |
| Fn + Home / End | Increase / decrease hue |
| Fn + Page Up / Page Down | Increase / decrease saturation |
| Fn + Left / Right | Previous / next effect |
| Fn + Up / Down | Increase / decrease brightness |

The scanner samples the DIP switches at startup. Reconnect after changes.
DIP 1 blocks Windows key locking and allows an existing lock to be cleared.
DIP 2 selects 6KRO when on and NKRO when off. DIP 3 is unused. DIP 4 maps
Right Win to Menu.

## Data Flash and recovery

The full-size port assumes the same CONFIG0 (`F7FFFF7C`) and CONFIG1
values as the SF. These combinations were exercised in the emulator.
The actual full-size factory values and loader behavior still need verification.

| MCU | PDID | Assumed stock CONFIG1 | PQMK CONFIG1 |
| --- | --- | --- | --- |
| NUC1261SE4AE, 128 KiB | `01205213` | `00013200` | `00010800` |
| NUC1261SG4AE, 256 KiB | `01205212` | `00032800` or `00033200` | `00030800` |

On a recognized stock layout, PQMK checks the settings area, erases the
CONFIG page, restores CONFIG0, writes CONFIG1 and resets. A power loss
during this operation can prevent booting into LDROM. PQMK skips the CONFIG
write when the boundary already matches. Unrecognized layouts leave
persistent storage disabled.

The last 62 KiB hold two SuperLumi slots, five 2 KiB wear-leveling pages,
the `CFL2` owner record and the loader request. On 256 KiB parts PQMK can
import an intact `CFL1` log and script from the earlier APROM prototype.
A simulated APROM update preserved the saved script and settings. VIA
resets keymaps and macros when the build date changes. Back up your VIA
configuration and script source before updating.

Hold Esc at startup for Bootmagic or use Fn + Esc at runtime. Both paths
request LDROM with `dLuN`. The emulator checks the marker, USB detach and
reset request. It does not execute Ducky's loader. The full-size target
requires an explicit `NU_ISP_DEVICE` for `pqmk flash`. Check the USB ID
of the intended loader first.

## Credits

The matrix, LED mapping, default keymap and DIP behavior are adapted from
[doombadroid's full-size QMK port](https://github.com/doombadroid/qmk_firmware/tree/1f95dfdf014c20c0e7cd174b18c5adec09d71b01/keyboards/ducky/one3/rgb).
The shared [linker script](../ld/NUC1261SG4AE.ld) adapts Alex Lewontin's work
under the [Apache License 2.0](../ld/Apache-2.0.txt).
