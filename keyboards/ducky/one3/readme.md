# Ducky One 3

| Model | Matrix | Lighting | VIA layers | Status |
| --- | --- | --- | --- | --- |
| [One 3 SF](sf/) | 5 × 15 | 200 Hz | 6 | ANSI tested on a 256 KiB board. ISO is experimental. |
| [One 3 RGB full-size](full/) | 8 × 16 | 125 Hz | 4 | **ANSI only, experimental, emulator only** |

Both models share the NUC1261 ChibiOS board configuration, matrix scanner,
DIP sampling, PDMA lighting driver, linker script and Data Flash handling.
Each model supplies its own wiring, USB product ID, keymaps, settings identifiers
and bootloader request. Use the build instructions for your model.

Both keymaps use the provisional VID `0x445B` from the QMK One 2 SF port.
The PID is the decimal number in the model name, written in hexadecimal.
These IDs are for development pending allocation. Update the firmware and
VIA definitions together when assigned IDs are available. The factory LDROM
uses separate USB IDs.
