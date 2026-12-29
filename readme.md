# PQMK

**Post-Quantum Mechanical Keyboard firmware.** No lattices were harmed.

PQMK is a fork of [QMK Firmware](https://github.com/qmk/qmk_firmware) that tracks QMK's `develop` branch. It adds wireless host switching, power management, live configuration and programmable lighting. On a tri-mode keyboard you can switch between USB, Bluetooth and a 2.4 GHz receiver with one firmware image. For shared features and keymap syntax, see [QMK's documentation](https://docs.qmk.fm).

PQMK is an independent project. It is not affiliated with or endorsed by the QMK project. It builds on the work of everyone who has contributed to QMK and to [tmk](https://github.com/tmk/tmk_keyboard) before it.

## Improvements to QMK

- **[Connection hosts](docs/features/wireless.md#connection-hosts).** Keyboards can register additional hosts, check connection state and connect or disconnect on demand. Drivers can implement Bluetooth profile keycodes. You can keep using the radio while charging over USB.
- **[USB suspend](docs/features/wireless.md#usb-suspend).** On ChibiOS, `USB_SUSPEND_NONBLOCKING` keeps the keyboard running when the computer sleeps, so you can switch to another host.
- **[Dynamic macros](docs/features/dynamic_macros.md#nonblocking-playback).** With `DYNAMIC_MACRO_ASYNC = yes`, recorded keystrokes play back without blocking the scan loop. Pressing a key cancels playback.
- **[RGB Matrix memory use](docs/features/rgb_matrix.md#shared-effect-storage).** Effects such as Digital Rain and Typing Heatmap share a buffer sized for the largest enabled effect that uses it.
- **Indicators with the backlight off.** Enable `RGB_MATRIX_INDICATORS_WHEN_DISABLED` or `LED_MATRIX_INDICATORS_WHEN_DISABLED` to keep battery and connection indicators visible when lighting is off.
- **[Tickless timing on WB32](docs/features/low_power.md#wb32-system-tick).** The system timer interrupts only when work is due. On the R87 Pro, the previous 100 kHz tick consumed 23% of CPU time.

## New core features in PQMK

- **[Low-power modes](docs/features/low_power.md).** Configure when an idle keyboard sleeps, how deeply it sleeps and what wakes it. Available power modes depend on the platform.
- **[Post Quantum Protocol (PQP)](docs/pqp.md).** Discover the keyboard's layout, remap keys and adjust lighting with `pqmk pqp`. PQP is experimental. **Export VIA mappings before switching.**
- **[SuperLumi lighting scripts](docs/features/superlumi.md).** Write an RGB Matrix effect and upload it over raw HID without reflashing. The keyboard checks the script, waits for a physical confirmation and runs it in short slices between scans. On supported boards, `--save` keeps a script across restarts. SuperLumi extends [LumiScript](https://github.com/YarmanKB/lumiscript) with loops, local variables, keyboard-sized arrays and access to recent key hits and the matrix. Most LumiScript scripts run unchanged. The included examples cover QMK's built-in RGB Matrix effects.
- **[Per-key lighting editor](docs/features/rgb_matrix.md#per-key-slots).** Choose colours directly on the keyboard and save up to three patterns. Reopen a pattern to change individual keys without clearing the rest.
- **[Bootloader access from the CLI](docs/features/rawhid.md#restarting-in-the-bootloader).** With `PQP_BOOTLOADER_ENABLE = yes`, run `pqmk bootloader` and confirm on the keyboard. For development on legacy firmware, `RAW_HID_BOOTLOADER_ENABLE = yes` enables `pqmk bootloader --legacy` without physical confirmation.

## Platforms and drivers

- **[MCS-51](platforms/mcs51/).** Build 8051 firmware with [mcc51](https://github.com/postqmk/mcc51) or SDCC. The [SinoWealth SH68F90](platforms/mcs51/sh68f90/) defaults to mcc51 and supports USB HID, flash-backed settings and PWM-driven matrix scanning and lighting. The [Onekey target](keyboards/handwired/onekey/mcs51/) uses SDCC and runs in uCsim.
- **[Linker](docs/features/wireless.md#linker-wireless-module) and [BK3632-compatible modules](docs/features/wireless.md#bk3632-compatible-spi-modules).** Linker uses UART and BK3632 uses SPI. Both drivers support Bluetooth profiles and 2.4 GHz receivers. See the [wireless guide](docs/features/wireless.md) for configuration.

## Keyboards added

On the R87 Pro and both Ducky One 3 models, `default` includes PQP and SuperLumi. Choose `static` for a fixed keymap. The R87 Pro keeps SuperLumi in both builds.

On the RK87 Tri-Mode and Sink87G RGB, `default` includes wireless and [PQP over USB](keyboards/royal_kludge/rk87/readme.md#pqp-over-usb) with mcc51. The SDCC build omits PQP.

| Keyboard | Features and hardware status |
| --- | --- |
| [Ducky One 3 SF (DKON2167ST)](keyboards/ducky/one3/sf/) | ANSI and experimental ISO in one image per keymap, PDMA lighting and flash-backed settings. At startup, DIP 1 enables the function-row shortcut and DIP 2 selects 6KRO (on) or NKRO (off). |
| [Ducky One 3 RGB full-size](keyboards/ducky/one3/full/) | 108-key ANSI. Shares the SF's GPIO scanner, PDMA lighting and Data Flash support. **Experimental, tested only in the emulator.** |
| [Royal Kludge R87 Pro Tri-Mode](keyboards/royal_kludge/r87pro_tri_mode/) | USB, three Bluetooth profiles and a 2.4 GHz receiver via the Linker module. PQP works over USB and the receiver. Includes a volume knob and side light bar. |
| [Royal Kludge RK87 Tri-Mode](keyboards/royal_kludge/rk87/readme.md) | USB NKRO, 2.4 GHz and all three Bluetooth slots tested on hardware. Supports the physical mode switches, Windows and Mac layouts, and all four status lamps. |
| [Royal Kludge Sink87G RGB](keyboards/royal_kludge/rk87/) | USB NKRO, media keys, Esc Bootmagic, PQP remapping and 2.4 GHz typing tested on revision 2101. PQMK adds experimental Bluetooth Classic and BLE support beyond the vendor's USB and 2.4 GHz modes. |

The RK87 Tri-Mode and Sink87G RGB ports are experimental and use different radio pins. **Do not cross-flash their images.**

## Contributions merged upstream

- **[ChibiOS-Contrib #472](https://github.com/ChibiOS/ChibiOS-Contrib/pull/472).** We added atomic GPIO pin access and software-triggered peripheral DMA (PDMA) transfers to the NuMicro NUC126 port. On the [Ducky One 3](keyboards/ducky/one3/), PDMA streams RGB data while the CPU scans the keyboard.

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
