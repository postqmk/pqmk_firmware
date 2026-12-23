# Ducky One 3 SF

Wired DKON2167ST, ANSI (67 keys) and **experimental ISO (68 keys)**.
Each keymap builds one image for both layouts and both flash sizes.
ChibiOS uses the common `NUC126SG4AE` register definitions.
PQMK reads the part ID at startup to locate the last 62 KiB of flash.

| MCU | Flash | PDID | Stock CONFIG1 | PQMK CONFIG1 |
| --- | --- | --- | --- | --- |
| NUC1261SE4AE | 128 KiB | `01205213` | `00013200` | `00010800` |
| NUC1261SG4AE | 256 KiB | `01205212` | `00032800` or `00033200` | `00030800` |

Both require CONFIG0 `F7FFFF7C`. A physical 256 KiB One 3 SF with CONFIG1
already at `00030800` retained its saved SuperLumi script and effect
selection when reflashed with the same development image. Automatic CONFIG
migration on ChibiOS and the 128 KiB variant have only been tested in
the emulator.

## Physical layouts

The supplied keymaps use `LAYOUT_all` so both switch patterns work without
reflashing. Custom keymaps can use `LAYOUT_ansi` or `LAYOUT_iso`. The old
`LAYOUT` name remains an alias for `LAYOUT_ansi`.

ISO has a tall Enter, a key beside Enter (`KC_NUHS`) and an extra key
beside the shorter left Shift (`KC_NUBS`). Select German in your operating
system for German QWERTZ. The shortcuts below use US physical positions.

The original firmware responded at matrix positions `[3,12]` and `[4,1]`
in the emulator. The ISO switch and LED wiring still need a physical test.
The default build drives both sets of LED positions. The VIA build lights
the selected layout. SuperLumi sees all 69 logical positions in either
layout. The two ISO positions follow the original 67 ANSI LED indices.

## Build and install

Use the pinned ChibiOS-Contrib revision with the Arm GNU toolchain.
Both keymaps use the provisional USB ID `445b:0877` (DKON2167ST).
The default build omits raw HID.

```sh
pqmk compile -kb ducky/one3/sf -km default
```

Install `nu-isp-cli` on your PATH. **Back up your layout and script source.
PQMK overwrites Ducky settings.** On the first normal boot from a recognized
stock layout, PQMK erases the CONFIG page, restores CONFIG0, sets CONFIG1
and resets the chip. Keep power connected. Losing power during that erase
and rewrite can prevent booting into LDROM. PQMK skips the CONFIG write
when the boundary already matches.

1. For a first install, hold D and L while plugging in the keyboard. Release them
   when Ducky LDROM appears as `0416:3f00`.
2. Run `nu-isp-cli -v 0416:3f00 info` and check the PDID and both CONFIG words against the values above.
3. Run `pqmk flash -kb ducky/one3/sf -km default -e NU_ISP_DEVICE=0416:3f00`.
   To install the binary you already built, use
   `nu-isp-cli -v 0416:3f00 flash ducky_one3_sf_default.bin` instead.
4. For later updates, hold Fn, then Right Shift, then tap Esc. When LDROM appears
   as `3233:5310`, run `pqmk flash -kb ducky/one3/sf -km default`.

D+L works independently of PQMK. Bootmagic on Esc during a normal cold plug
requests LDROM and preserves settings.

## VIA and SuperLumi

Build the combined keymap with

```sh
pqmk compile -kb ducky/one3/sf -km superlumi
```

This produces `ducky_one3_sf_superlumi.bin`. Use `-km superlumi` in the flash
commands above. Both features share one raw HID interface. A host program
with access can change key mappings. Direct raw HID bootloader requests
remain disabled unless explicitly enabled.

**For private testing only.** Replace the provisional USB ID in both the
firmware and VIA definition before distribution.

Load the [V3 definition](../../../../docs/keyboard_files/ducky/one3sf-via.json)
in VIA's Design tab. Under **Layouts → Physical layout**, choose **ANSI**
(default) or **ISO**. VIA saves the selection without changing remaps.
The six layers in order are base, F-row lock, Fn, numbers, mouse/lighting
and system.
VIA resets its keymap, macros and layout options when the firmware build
date changes. Export your VIA configuration before updating. This reset
also happens once when switching from a build with the experimental VIA
signature. RGB settings and saved SuperLumi scripts are stored separately.

Turn the lighting on, then run these commands from the PQMK checkout.

```sh
pqmk superlumi-upload --legacy --device 445b:0877 --info
pqmk superlumi-upload --legacy --device 445b:0877 --save quantum/superlumi/examples/chomper.slumi
```

When the two keys blink, hold Fn and tap Delete. Confirmation uses the
physical positions even after remapping. Release all keys and wait two seconds
after saving so the wear-leveling driver can commit the selected effect. Omit
`--save` to try a script in RAM. To remove the saved script, turn on lighting
and run `pqmk superlumi-upload --legacy --device 445b:0877 --erase`.

Both keymaps include all 50 built-in RGB Matrix effects. The SuperLumi
keymap adds the script as mode 51.

## Default keymap

The DIP switches are read at startup. DIP 1 enables the F-row lock shortcut.
DIP 2 selects six-key rollover when on and NKRO when off. At startup the
firmware updates the saved rollover mode only if it differs from DIP 2.
DIP 3 and 4 are unused.
The lock indicators are Caps (white), Scroll (magenta), Win (red) and F-row (orange).

Hold Fn first. Keys in each row correspond to the actions in order.

| With Fn | Action |
| --- | --- |
| Esc, 1 through =, Backspace | Grave, F1–F12, Delete |
| Backslash (ANSI) or the key left of Enter (ISO) | Toggle F-row lock until reboot. Hold Fn again for numbers while locked. |
| Tab | Caps Lock |
| Q W E | Previous track, play/pause, next track |
| A S D N | Mute, volume down, volume up, calculator |
| I O P [ ] | Insert, Pause, Page Up, Home, Print Screen |
| K L ; ' | Scroll Lock, Up, Page Down, End |
| Comma, period, slash | Left, Down, Right |

| With Fn and either Alt | Action |
| --- | --- |
| W A S D | Move mouse up, left, down, right |
| Q E R F | Left click, right click, scroll up, scroll down |
| Win or Down | Toggle Windows key lock |
| T | Cycle effects or resume lighting. Hold for three seconds to turn off. |
| Up | Toggle background lighting |
| Left / Right | Dim / brighten |
| Comma / slash | Slow down / speed up |
| Z X C | Increase red, green or blue by one step, wrapping after ten steps |
| V | Clear the color mix to black |
| Space | Return to solid color and advance the hue |

Standard RGB Matrix hue and saturation keys exit manual color mixing.
Brightness and speed keys preserve the mix.

The RGB driver refreshes five row slots at 200 Hz using PDMA. It skips dark rows
and stops transfers for an entirely black frame, including indicators.
To omit lighting, build with `-e RGB_MATRIX_ENABLE=no`.

## Storage and recovery

PQMK wear leveling provides 1,536 bytes of logical EEPROM. Settings and
scripts saved with `--save` live in Data Flash so updates that erase only
APROM can retain them. The 256 KiB build can import the previous CSF1 log
and saved script once, **only if they survived the first update**. A full
erase can still remove all settings. In the emulator, reinstalling Ducky
V1.16 restored the stock CONFIG1 and rebuilt factory settings.

An unrecognized partition or settings header disables persistent storage.
A red Esc can indicate unavailable storage. Flash operations briefly pause
lighting and can delay scanning. Keep power connected during saves.

| SE address | SG address | Use |
| --- | --- | --- |
| `0x00000–0x107ff` | `0x00000–0x107ff` | Common application limit |
| `0x10800–0x127ff` | `0x30800–0x327ff` | Earlier bare-metal journal, left intact |
| `0x14800`, `0x18000` | `0x34800`, `0x38000` | SuperLumi A metadata and payload |
| `0x15000–0x17fff` | `0x35000–0x37fff` | Six 2 KiB wear-leveling pages |
| `0x1a000`, `0x1c000` | `0x3a000`, `0x3c000` | SuperLumi B metadata and payload |
| `0x1e000` | `0x3e000` | CSF2 header and migration status |
| `0x1f800` | `0x3f800` | Ducky loader request page |

Bootmagic requires a cold `SuiL` record. After USB configuration QK_BOOT also
accepts a complete `RuiL` record left by ISP. Both paths check the marker
page, write and verify `dLkD`, detach USB and reset into LDROM.
Use D+L if an application request fails.

## Shared implementation

- ChibiOS owns startup, the 1 kHz periodic kernel tick and USB. Board code
  trims HIRC48 against USB SOF. The HAL uses separate hardware slots for
  IN and OUT, so the two raw HID directions share a logical endpoint number.
- The scanner reads the DIP switches once and releases PE9 before driving
  the rows. It writes individual pins through GPIO aliases and samples ports
  A, B and E once per selected row. The three-microsecond release guard
  extends to 30 microseconds on a slow column. Both intervals use local
  delays to avoid sleeping for a whole kernel tick.
- TMR1 starts one LED row every millisecond. PDMA channel 0 streams a
  precomputed clock and data pattern to masked PC0/2/3. PWM0 supplies the
  2 MHz grayscale clock. USB has higher priority than either lighting IRQ.
  The two frame buffers store eight bits per color and the encoder expands
  each to 16 bits. Each revision supplies its own wiring and LED map.
- Dark rows keep their time slots and skip transfers. A black frame stops
  TMR1 until a non-black frame arrives, including a lock indicator. A DMA
  fault blanks the output and leaves keyboard scanning available.

The [shared One 3 drivers](../) support the 15- and 16-column
wiring variants. Each board supplies its matrix pins, LED map, row outputs,
store ID and loader request. This target builds only the SF.

## Credits

Thanks to [doombadroid](https://github.com/doombadroid) for reverse engineering
the full-size One 3 RGB and publishing the [original QMK port](https://github.com/doombadroid/qmk_firmware/tree/1f95dfdf014c20c0e7cd174b18c5adec09d71b01/keyboards/ducky/one3/rgb).
PQMK uses its ChibiOS board files and adapts its configuration and
USB clock trimming code from `mbi5042.c`. The full-size port also
documents how the DIP switches share matrix pins and how the stock firmware
requests LDROM. Its MBI5042 driver provided a reference for the LED
wiring and serial protocol used by the SF’s PDMA driver.

The [linker script](../ld/NUC1261SG4AE.ld) adapts Alex Lewontin’s work
from that port, distributed under the [Apache License 2.0](../ld/Apache-2.0.txt).
