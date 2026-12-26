# Ducky One 3

| Model | Matrix | Lighting | PQP layers | Status |
| --- | --- | --- | --- | --- |
| [One 3 SF](sf/) | 5 × 15 | 200 Hz | 6 | ANSI tested on a 256 KiB board. ISO is experimental. |
| [One 3 RGB full-size](full/) | 8 × 16 | 125 Hz | 4 | **ANSI only, experimental, emulator only** |

Both models share the NUC1261 ChibiOS board configuration, matrix scanner,
DIP sampling, PDMA lighting driver, linker script and Data Flash handling.
Each model supplies its own wiring, USB product ID, keymaps, settings identifiers
and bootloader request. Use the build instructions for your model.

## Build profiles

Both models use `default` for [PQP](../../../docs/pqp.md) and SuperLumi.
Use `static` for a fixed keymap without raw HID or SuperLumi. Both profiles
include NKRO, RGB Matrix and wear-leveled storage. If upgrading from the
former `superlumi` VIA build, [export the keymap and macros](../../../docs/pqp.md#preserving-a-keymap)
before flashing. The old `pqp` keymap is now `default`.

Both models use the provisional VID `0x445B` from the QMK One 2 SF port.
The PID is the decimal number in the model name, written in hexadecimal.
These IDs are for development pending allocation. Update the firmware and
VIA definitions together when assigned IDs are available. The factory LDROM
uses separate USB IDs.
