# Ducky One 3 SF

Wired US ANSI DKON2167ST, 67 keys. Each keymap builds one image for both
flash sizes. ChibiOS uses the common `NUC126SG4AE` register definitions.

## Build and install

Use the pinned ChibiOS-Contrib revision with the Arm GNU toolchain.
The default build uses the provisional USB ID `445b:0877` and omits raw HID.

```sh
pqmk compile -kb ducky/one3/sf -km default
```

## Default keymap

The DIP switches are read at startup. DIP 1 enables the Fn+Backslash shortcut.
DIP 2 selects six-key rollover when on and NKRO when off.
DIP 3 and 4 are unused.

Hold Fn first. Keys in each row correspond to the actions in order.

| With Fn | Action |
| --- | --- |
| Esc, 1 through =, Backspace | Grave, F1–F12, Delete |
| Backslash | Toggle F-row lock until reboot. Hold Fn again for numbers while locked. |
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

## Shared implementation

- ChibiOS owns startup, the 1 kHz periodic kernel tick and USB. Board code
  trims HIRC48 against USB SOF. The HAL uses separate hardware slots for
  IN and OUT, so the two raw HID directions share a logical endpoint number.
- The scanner reads the DIP switches once and releases PE9 before driving
  the rows. It writes individual pins through GPIO aliases and samples ports
  A, B and E once per selected row. The three-microsecond release guard
  extends to 30 microseconds on a slow column. Both intervals use local
  delays to avoid sleeping for a whole kernel tick.

The [shared One 3 drivers](../) support the 15- and 16-column
wiring variants. This target builds only the SF.

## Credits

Thanks to [doombadroid](https://github.com/doombadroid) for reverse engineering
the full-size One 3 RGB and publishing the [original QMK port](https://github.com/doombadroid/qmk_firmware/tree/1f95dfdf014c20c0e7cd174b18c5adec09d71b01/keyboards/ducky/one3/rgb).
PQMK uses its ChibiOS board files and adapts its configuration and
USB clock trimming code from `mbi5042.c`. The full-size port also
documents how the DIP switches share matrix pins.

The [linker script](ld/NUC1261SG4AE.ld) adapts Alex Lewontin’s work
from that port, distributed under the [Apache License 2.0](ld/Apache-2.0.txt).
