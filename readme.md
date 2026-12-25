# PQMK

**Post-Quantum Mechanical Keyboard firmware.** No lattices were harmed.

PQMK is a fork of [QMK Firmware](https://github.com/qmk/qmk_firmware). It follows QMK's `develop` branch closely and adds what QMK doesn't take yet, starting with first-class support for wireless keyboards: USB, Bluetooth and 2.4 GHz in one firmware, with the keyboard choosing its connection at runtime.

PQMK is an independent project. It is not affiliated with or endorsed by the QMK project, but it builds on the work of everyone who has contributed to QMK, and of [tmk](https://github.com/tmk/tmk_keyboard) before it.

## What PQMK adds

**SuperLumi lighting scripts.** Write your own RGB matrix effects as small scripts and upload them to a running keyboard over raw HID, without reflashing; on keyboards with storage for it, `--save` keeps one across restarts. SuperLumi extends [LumiScript](https://github.com/YarmanKB/lumiscript): most LumiScript scripts run as they are (only names that SuperLumi made keywords need changing), and SuperLumi adds loops, locals, arrays sized to the keyboard, and keyboard inputs such as recent key hits and the key matrix. The keyboard checks each script, runs it only once you confirm the upload with a key press on the keyboard, and runs it in short slices so it never holds up typing. Every core QMK RGB matrix effect comes as a SuperLumi script, as a starting point for your own. See [the SuperLumi documentation](docs/features/superlumi.md).

**Connection hosts.** QMK's fixed USB / Bluetooth / 2.4 GHz split becomes a table of hosts, and keyboards can register their own. Building on that:
- hosts can have `connect`/`disconnect` and `is_connected` callbacks;
- the Bluetooth profile keycodes are implemented, for drivers that support profiles;
- USB can be stopped while another host is active, so a keyboard on a cable can still use its radio;
- on ChibiOS, USB suspend can be handled without blocking (`USB_SUSPEND_NONBLOCKING`), so the keyboard keeps running, and can switch to wireless, while the USB host sleeps.

**[PQP](docs/pqp.md).** The R87 Pro Tri Mode, Ducky One 3 SF and One 3 Full enable PQP by default. Use `pqmk pqp` for discovery, remapping and lighting. Export VIA mappings before switching. `PQP_BOOTLOADER_ENABLE = yes` separately enables physically confirmed `pqmk bootloader`.

**Restarting legacy firmware in the bootloader from the computer.** For development, `RAW_HID_BOOTLOADER_ENABLE = yes` lets `pqmk bootloader --legacy` restart a running keyboard in its bootloader over raw HID, ready for flashing. See [Raw HID](docs/features/rawhid.md#restarting-in-the-bootloader).

**A tickless system tick on WB32.** WB32 keyboards no longer spend about a quarter of their CPU time on a 100 kHz timer interrupt: the tick only interrupts when something is due. See [the low power documentation](docs/features/low_power.md#wb32-system-tick).

**Indicators with the lighting off.** With `RGB_MATRIX_INDICATORS_WHEN_DISABLED` (or the LED matrix equivalent), indicators such as battery and connection status stay visible when the per-key lighting is turned off.

**Platforms, drivers and keyboards**

- The [MCS-51 platform](platforms/mcs51/) builds 8051 firmware with SDCC. Its [Onekey target](keyboards/handwired/onekey/mcs51/) runs in uCsim.
- The [NuMicro NUC1261 platform](platforms/chibios/mcu_selection.mk) uses ChibiOS with atomic GPIO pin access and PDMA support from [ChibiOS-Contrib](lib/chibios-contrib/).
- The Linker wireless driver supports Bluetooth and 2.4 GHz on tri-mode keyboards.
- The [Ducky One 3 SF (DKON2167ST)](keyboards/ducky/one3/sf/) supports ANSI and experimental ISO in one image per keymap. It uses PDMA for per-key RGB and saves settings in flash. At startup, DIP 1 enables the function-row shortcut and DIP 2 selects 6KRO (on) or NKRO (off). The default keymap includes PQP and SuperLumi.
- The [Ducky One 3 RGB full-size (108-key ANSI)](keyboards/ducky/one3/full/) shares the SF’s GPIO scanner, PDMA lighting and Data Flash support. **Experimental, tested only in the emulator.**
- The [Royal Kludge R87 Pro (tri-mode)](keyboards/royal_kludge/r87pro_tri_mode/) supports USB, Bluetooth and 2.4 GHz.
- The [Royal Kludge RK87 Tri-Mode and Sink87G RGB](keyboards/royal_kludge/rk87/) use the SinoWealth SH68F90 platform. Both support USB NKRO, media keys, PQP with mcc51, Bluetooth and [2.4 GHz typing](docs/features/wireless.md#bk3632-compatible-spi-modules). Bluetooth on the Sink87G RGB is experimental.

See [the wireless documentation](docs/features/wireless.md) for the details.

Everything else is QMK: the features, keyboards, keymaps and tools all work as they do there, and [QMK's documentation](https://docs.qmk.fm) applies.

## Getting started

PQMK has its own command, `pqmk`, from the [PQMK CLI](https://github.com/postqmk/pqmk_cli), a fork of the QMK CLI. It takes the same subcommands as `qmk`, but keeps its own settings (`~/.config/pqmk/pqmk.ini`, `PQMK_HOME`, `PQMK_USERSPACE`), so it can be installed next to an existing QMK setup without either affecting the other. Both share QMK's toolchains, so set those up first as in [QMK's guide](https://docs.qmk.fm/newbs_getting_started).

The PQMK CLI isn't on PyPI yet; install it from a checkout, for example with pipx (add `--system-site-packages` if QMK's Python requirements are already installed system-wide):

```sh
pipx install /path/to/pqmk_cli
pqmk setup
```

Building and flashing work as in QMK, for example:

```sh
pqmk compile -kb royal_kludge/r87pro_tri_mode -km default
pqmk flash -kb royal_kludge/r87pro_tri_mode -km default
```

`make` uses `pqmk` when it's installed, and falls back to `qmk` otherwise.

If you already have a QMK checkout, you can add PQMK as a remote instead:

```sh
git remote add pqmk https://github.com/postqmk/pqmk_firmware.git
git fetch pqmk
git switch -c pqmk-main pqmk/main
```

## How PQMK relates to QMK

- **`main` is regularly merged with QMK's `develop` branch,** so new keyboards, features and fixes from QMK arrive here too. It is never rebased, so clones and open pull requests stay valid.
- **Changes that could go upstream** are developed as branches on QMK's `develop` and offered to QMK when there's interest. PQMK carries them in the meantime.
- **QMK's names are kept:** keycodes, configuration options and the CLI's subcommands are unchanged, so keymaps and userspace code work in both. Only the command itself is called `pqmk`, so it doesn't clash with an installed `qmk`.

## Contributing

Pull requests are welcome. Base them on `main`, or on QMK's `develop` if the change could also go upstream. QMK's [coding conventions](https://docs.qmk.fm/coding_conventions_c) and [PR checklist](https://docs.qmk.fm/pr_checklist) apply.

## License

Like QMK, PQMK is licensed under the GNU General Public License, version 2 or later. Some files are under compatible licenses; see the header of each file.
