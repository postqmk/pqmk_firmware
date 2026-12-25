# Royal Kludge RK87 Tri-Mode and Sink87G RGB

Experimental SH68F90 / SH68F90A ports for two related ANSI TKL keyboards.
Choose the target that matches the PCB. **Do not cross-flash** the images.
P4.4 drives chip select on the Tri-Mode and is an input on the Sink87G.

| Target | Stock USB ID | Reference | Wireless keymap |
| --- | --- | --- | --- |
| `royal_kludge/rk87/tri_mode` | `258a:00c3` | RK87 Tri-Mode firmware 1007 (update 2149) | Three Bluetooth profiles and 2.4 GHz |
| `royal_kludge/rk87/sink87g_rgb` | `258a:01ff` | Sink87G RGB revision 2101 | Three Bluetooth profiles and 2.4 GHz |

The parent supplies the 17 × 6 ANSI matrix, scanner, keymaps, lighting,
storage and power management. Each child selects its USB identity, radio
pins, timings, switches and indicators.
The former `royal_kludge/rk87_tri_mode` name aliases the Tri-Mode target.

The Sink87G RGB revision 2101 has passed USB typing, NKRO, PQP remapping
and 2.4 GHz typing tests on hardware. **Bluetooth is experimental.** PQMK
enables Bluetooth Classic and BLE on the existing radio. Royal Kludge
supports only USB and 2.4 GHz on this model.

On the RK87 Tri-Mode, the PQP build passed USB typing,
NKRO, RGB, all four status lamps, Windows/Mac layout selection and
settings retention. The PQP description and all four default keymap
layers matched the build. Typing worked over the dongle and Bluetooth
in the initial hardware test. Both physical switches and the host
shortcuts worked, including all three Bluetooth slots (Fn + Q/W/E).
The charging lamp blinked while charging. At full charge in USB mode,
the lamp turned off and PQP still reported a full battery. Switching to
wireless with the cable connected turned the lamp back on.

### Controls

- **Fn + A** selects Windows. **Fn + S** selects Mac. The selection
  persists across restarts. On Mac, left Win is Option and the Alt keys
  are Command. Both systems send plain F1–F12.
  The [Fn row](#function-keys) differs on F1–F4 between Windows and Mac.
- **Fn + Q/W/E** select Bluetooth slots 1/2/3. **Fn + R** selects
  the dongle and **Fn + T** selects USB. The Tri-Mode has a second
  switch for choosing the dongle or the last Bluetooth slot.
- With mcc51 and RGB Matrix, **Fn + 1/2/3** select
  [custom lighting slots](../../../docs/features/rgb_matrix.md#per-key-slots).
  With RGB on and brightness above zero, press **Fn + PrtSc** to edit
  the selected pattern. Caps and Win lock blink while editing. Release Fn
  and tap keys to cycle their colours. **Fn + Delete** clears the pattern
  only while editing. Press **Fn + PrtSc** again to save.
- On the Tri-Mode, Caps Lock and Scroll Lock follow the host. Fn + Win toggles the Win
  lock lamp. The fourth lamp blinks while charging. At full charge it
  turns off in USB mode and stays solid in Bluetooth or dongle mode
  while plugged in. All four use the PWM driver on wireless builds, including
  with the key backlight off. The USB-only `wired` keymap omits this driver.

**Independent hardware recovery is unverified.** Before flashing either
board, confirm the board revision and arrange a way to restore
the original firmware if the application cannot run Bootmagic.

## Build and test

Both boards default to [mcc51](https://github.com/postqmk/mcc51) with
the SH68F90 CPU profile. Put `mcc51`, `sdas8051` and `sdld` on PATH.
The mcc51 Linux release includes the assembler and linker. For a local
build, set `MCC51` to the compiler executable. The smoke tests also need
uCsim's `s51`.

| Keymap | mcc51 | SDCC | Smoke test option |
| --- | --- | --- | --- |
| `default` | Wireless and writable PQP | Wireless without PQP | None |
| `pqp` | Same as default | Unsupported | `--pqp` |
| `wireless` | Wireless without PQP | Wireless without PQP | `--wireless` |
| `wired` | USB only, no lighting | USB only, no lighting | `--wired` |

For PQP, put `llc` and `llvm-objcopy` on PATH as well.

The wireless builds with mcc51 share a foreground
timestamp in direct RAM. Pass `-e SCAN_TIME_ENABLE=no` to `pqmk compile`
to compare with live timer reads. The hardware PWM watchdog, debounce,
USB and radio timing still use the live timer.

Each board has its own profile for mcc51 0.2.0 or later
([Tri-Mode](tri_mode/mcc51.profile), [Sink87G](sink87g_rgb/mcc51.profile)).
It records how frequently code runs in simulation
so the compiler can share infrequent instruction sequences and reserve
direct RAM for hot data. Normal builds need only the stored profile.
For a build without it, pass `-e MCC51_PROFILE=` to `pqmk compile`.

Substitute `tri_mode` for `sink87g_rgb` to profile the Tri-Mode.
After substantial changes, use [keebsim](https://github.com/postqmk/keebsim)
to profile the wired, wireless and PQP builds. Training disables outlining,
so simulator images can use the space up to the journal at `0xCE00`.
**Never flash a training image.** The second command compares flash use
and foreground polling rates with and without the stored profile. Both
comparison builds keep the normal 48 KiB limit.

```sh
pqmk profile -kb royal_kludge/rk87/sink87g_rgb -km wired -km wireless -km default -km pqp
pqmk profile -kb royal_kludge/rk87/sink87g_rgb -km wired -km wireless -km default -km pqp --compare
```

To use [SDCC](../../handwired/onekey/mcs51/readme.md) instead, set
`MCS51_CC=sdcc` in the environment. For example, run
`MCS51_CC=sdcc pqmk compile -kb royal_kludge/rk87/sink87g_rgb -km wireless`.

From the firmware root, run

```sh
pqmk compile -kb royal_kludge/rk87/tri_mode -km default
python3 keyboards/royal_kludge/rk87/smoke.py tri_mode
pqmk compile -kb royal_kludge/rk87/sink87g_rgb -km default
python3 keyboards/royal_kludge/rk87/smoke.py sink87g_rgb
```

The build produces `royal_kludge_rk87_<board>_<keymap>.hex` and leaves the
linker map and memory summary in `.build/`. No vendor firmware is required.
The linker limits code to the first 48 KiB to stay below the observed
vendor settings area and reserves XRAM address zero in the 4 KiB RAM bank.

The test runs the compiled HEX on an 8052 core. It injects pin levels
based on the selected drive line and supplies USB events through the
peripheral registers. It checks control transfers, all 87 key positions,
boot and NKRO reports, endpoint backpressure, protocol changes with a
held key, media usages, transparent keys and Fn shortcuts.
The reported peak stack pointer covers those paths only. The simulator
cannot establish electrical behavior, USB bus timing or physical wiring.

## Bootmagic and recovery

**For routine PQMK updates, use Fn + Esc.** Connect a USB data
cable. On wireless builds, select USB with Fn + T.
Wait a second after changing settings, then hold Fn and tap Esc.
This default binding (`QK_BOOT`) requests ISP (`0603:1020` on the Sink87G) without
changing saved settings. The shortcut is ignored while a radio host
is selected. Raw HID is optional. Back up your settings before flashing.
A full application write can still overwrite the [journal](#settings).

**For recovery, hold Esc while powering on in wired mode.** Keep it held
until ISP appears. On both boards this requests a settings reset even if
you leave ISP without flashing. Turn the wireless switch off before
unplugging so the battery cannot keep the MCU running. Bootmagic checks
the physical switch at `[0, 0]` before USB and radio initialization on
all keymaps, so it works even if you remapped Esc or removed `QK_BOOT`.

On the writable PQP keymap, the next startup restores the
default key assignments, including the Fn layer. Stored text macros
survive if the journal and PQP storage format are preserved. Reassign
their macro keys to use them again.

To reboot, press Fn + Insert.
`QK_REBOOT` saves pending EEPROM changes, disconnects USB and restarts
the application using the SH68F90 OVL reset (manual §8.8.1).
Hardware confirmation is pending.

### Getting into ISP

- **Stock 2149 application, USB `258a:00c3`.** The second HID interface
  exposes feature report 5. The stock SET_REPORT handler at `0x9623`
  checks for that report on interface 1. Its data handler at `0x9e93`
  recognizes `05 75` and branches to `0xabc1`. This is the command sent
  by [sinowisp](https://github.com/karstx/sinowisp/blob/8290646f382900d77cdbecd139e9669f07fd5d96/src/device_selector.rs#L558-L562).
  I found no stock startup key combination in the supplied application.
- **Stock Sink87G revision 2101, USB `258a:01ff`.** The same request
  entered ISP on the reference keyboard. Its stock handler at `0x8c5c`
  branches to `0x9996`. The bootloader enumerated as `0603:1020` with
  zero interrupt endpoints. On Linux, grant access to the bootloader
  USB device as well as the application's HID interface. A full ISP read
  succeeded and the stock keyboard reappeared after reboot.
- **PQMK application.** Use Esc at startup. The second PQMK HID interface
  does not implement the stock USB command. All three applications
  disable interrupts and jump to `0xff00` with A = `0x5a` and B = `0xa5`.
- **Already in ISP.** Look for `0603:1020` on interface 0 with feature reports
  5 and 6. This is the expected SH68F90 ISP identity, shared by many boards.
  Sinowisp also searches for a device already in ISP. Disconnect other
  matching keyboards before selecting a device. Neither board has a preset in
  sinowisp 2.1.0 at revision `8290646`. Use the SH68F90 platform and the
  actual application IDs. The RK61 preset has a different product ID.

Inspect the descriptors without requesting an ISP transition using

```sh
sinowisp list --vendor_id 0x258a --product_id 0x00c3
sinowisp list --vendor_id 0x258a --product_id 0x01ff
sinowisp list --vendor_id 0x0603 --product_id 0x1020
```

### Backups and failed updates

**Sinowisp reads can modify flash.** Even a bootloader-only read sends
[enable firmware](https://github.com/karstx/sinowisp/blob/8290646f382900d77cdbecd139e9669f07fd5d96/src/flasher.rs#L22-L33)
before reading. This can mark an incomplete application bootable at
`0xeffb`. Avoid a diagnostic read after an interrupted write. If the device
is already in ISP, preserve that access while preparing recovery.

For a **working stock application** with confirmed IDs and flash geometry,
use only the backup command matching your board.

```sh
sinowisp read --platform sh68f90 --vendor_id 0x258a --product_id 0x00c3 -s full rk87-full.bin
sinowisp read --platform sh68f90 --vendor_id 0x258a --product_id 0x01ff -s full sink87g-full.bin
```

Expect 65,536 bytes including the last 4,096 bytes of ISP. Compare the
last 4 KiB with [known bootloader hashes](https://github.com/karstx/sinowisp#bootloader-support).
ISP redirects reset vector reads. Keep this logical backup separate from
a physical ICP dump. The RK87 update contains only the 61,440-byte
application. A full backup must never be supplied as an application image.
The PQMK linker cap of 48 KiB does not preserve settings during flashing.
Sinowisp can erase and pad the entire application region.

If a broken application is marked bootable, neither its USB handler nor
Bootmagic may run. No independent factory chord is confirmed. The S+M+K
chord described by [SMK](https://github.com/karstx/smk/blob/dbd5c54e7607dfd584da3d4690b6d113925c976a/docs/bootloader.md)
requires its replacement bootloader. The independent recovery candidate
is [ICP with sinodude](https://github.com/karstx/sinodude), using a
compatible programmer such as SinoLink. The programming pads, voltage
and protection state still need confirmation.

### What has been tested

The smoke test checks the ISP destination and registers with Esc held and
normal startup with Grave held. It stops before executing ISP code. The
RK87 update lacks the actual bootloader. On the Tri-Mode with its factory firmware,
ISP entry, a full logical read and return to stock USB worked. Its 4 KiB
ISP matches the Sink87G 2101 byte for byte. Both have MD5
`cfc8661da8c9d7e351b36c0a763426aa`, a known SH68F90 / SH68F90A image.
On the Sink87G, the stock read, wired PQMK flash, USB enumeration and
typing worked on hardware. Reconnecting with Esc held entered the
original ISP (`0603:1020`). This requires a working application.

## Experimental wireless keymap

The `default`, `wireless` and `pqp` keymaps use the
[shared BK3632 driver](../../../docs/features/wireless.md#bk3632-compatible-spi-modules)
and the existing radio firmware.

At startup and after a switch change, the Sink87G selects USB when OFF
and restores the last wireless choice when ON. Fn + Q/W/E remember a
Bluetooth profile. Fn + R remembers the dongle, which is also the default.
Fn + T selects USB without changing the saved wireless choice.
For example, after Fn + W then Fn + T, switching OFF and back ON restores
BT2. Turn the switch ON before disconnecting USB for battery use.

The firmware samples P5.5 and, on the Tri-Mode in wireless mode, P5.6.
It applies each position after 20 ms of stable input. An Fn selection takes effect immediately and lasts until the next
switch change or restart.

On a revision 2101 Sink87G with its paired receiver (`25a7:fa70`),
wireless typing worked on USB power and continued on battery.
Bluetooth pairing and typing worked on profile 1 in a test build.
The driver now queues reports while waiting for the radio to acknowledge
them. This fixed the missed key presses and releases observed in earlier
Bluetooth Classic and BLE builds.
On the wireless-mode build, selecting BT2, switching to USB
and power-cycling with the switch ON restored BT2 automatically.
The exact radio model and fresh dongle pairing remain unverified.

```sh
pqmk compile -kb royal_kludge/rk87/tri_mode -km wireless
python3 keyboards/royal_kludge/rk87/smoke.py tri_mode --wireless
pqmk compile -kb royal_kludge/rk87/sink87g_rgb -km wireless
python3 keyboards/royal_kludge/rk87/smoke.py sink87g_rgb --wireless
```

The simulator supplies synthetic ACK transitions and status bits and decodes
the outgoing SPI traffic. It verifies the configured links, key presses
and releases, a pairing request, and the switch back to USB. It cannot
establish an over-the-air connection or verify pairing with a real device.

Both boards use SCK P4.7, MOSI P0.4, MISO P0.3, WAKE P0.2 and ACK P4.1.
CS is P4.4 on the Tri-Mode and P7.5 on the Sink87G. The Sink87G stock
firmware includes Bluetooth packet builders, but its normal switch path at
`0x6c24` selects USB or dongle. PQMK exposes Bluetooth on the Fn layer.

On the first Bluetooth selection, PQMK sends the two discovery names
before connecting to the selected profile. This takes about 450 ms.

| Board | BLE | Classic |
| --- | --- | --- |
| [RK87 Tri-Mode](tri_mode/radio_names.json) | `RK87 BLE` | `RK87 Classic` |
| [Sink87G RGB](sink87g_rgb/radio_names.json) | `Sink87G BLE` | `Sink87G Classic` |

After both acknowledgements, PQMK saves a fingerprint in
[keyboard settings](#settings). Subsequent boots skip these writes and delays
until the names change or settings are reset. USB and dongle selections
never program Bluetooth names.

The build generates the names and fingerprint from each board's
`radio_names.json`. A keymap
can override `BK3632_NAME_BLE` or `BK3632_NAME_CLASSIC` in `config.h`.
The driver then computes the fingerprint at runtime, which costs about
1 KiB of extra code on this MCU.

Hold Fn + P for three seconds only when you want to pair. Use a spare
profile to avoid replacing an existing pairing. With the dongle selected, holding
Fn + P requests dongle pairing instead.

The Tri-Mode stock application sends packets at `0x8501`, shifts
out bytes at `0xa58e` and reads the four-byte status at `0x8e21`. The
link command at `0x99ef` and keyboard packet at `0x7122` also match
[SMK's BK3632 protocol](https://github.com/karstx/smk/tree/dbd5c54e7607dfd584da3d4690b6d113925c976a/src/peripherals/bk3632).
The Sink87G has matching packet builders at `0x86a3` and `0x603a`.
The wireless keymap supports five ordinary keys plus modifiers.

### PQP over USB

The mcc51 `default` and `pqp` keymaps include the wireless shortcuts.
Select USB with Fn + T. Bluetooth and the dongle still carry keyboard reports. Only the active
USB host can use PQP.

Use mcc51 with matching LLVM tools (`llc` and `llvm-objcopy`) on PATH.
The build extracts the protocol metadata from a temporary object.
The object is never linked into the keyboard firmware.

```sh
pqmk compile -kb royal_kludge/rk87/tri_mode -km pqp
python3 keyboards/royal_kludge/rk87/smoke.py tri_mode --pqp
pqmk compile -kb royal_kludge/rk87/sink87g_rgb -km pqp
python3 keyboards/royal_kludge/rk87/smoke.py sink87g_rgb --pqp
```

A firmware update that preserves the PQP keymap keeps existing bindings.
The new bindings apply on first use or after a settings reset.
To keep custom bindings, edit the existing map in the configurator.

Both boards have four writable layers in the default PQP build.
Layers 0 and 1 are Windows and Windows Fn. Layers 2 and 3 are Mac
and Mac Fn. The 817-byte map includes a layout byte. Sixteen text macros
share 159 bytes, making a combined restore 976 bytes. The two local recording slots remain in RAM.

Use Fn + Delete when the client asks for confirmation and those keys
blink. These are fixed matrix positions even after remapping. Enable
RGB Matrix first. The blink works at zero brightness. A different key
cancels the request. Discovery, layer events, diagnostics and RGB
preview/save/revert remain available. Use Fn + Esc for ISP.

The writable profile also exposes [PQP connection and power](../../../docs/pqp.md#connection-and-power-0x05).
`pqmk pqp power` reports the last battery sample from wireless operation.
A fresh USB boot reports 255 (unknown). The Sink87G has no charger reading.
The Tri-Mode uses P7.5 for cable sense and P7.7 for charge completion. `sleep_ms` changes the idle Sleep timeout until restart.
Host selection via PQP is temporary and uses the same pairing indicator
as Fn + P. Return to USB for further requests.

**Switching to the writable profile resets the previous settings.**
There is no import from the smaller journal. For a fixed profile, append
`-e PQP_STATIC_LAYERS=4` on either board. It uses the wireless keymap’s journal size and offers read-only map and backup
blobs without text macros or uploads.

The simulator checks the actual two-packet USB interface, live typing
during staging, confirmed map and macro changes, rollback and cold boot.
On revision 2101, a remap survived a power cycle. A combined keymap and
macro upload, text playback, and a map-only restore also worked on hardware.

### Lighting

All wireless builds use RGB Matrix for all 87 switches.
USB, 2.4 GHz and Bluetooth share one lighting profile. The first boot
starts in dim solid green. Wireless lighting uses the same brightness
as USB, including on battery. Use Fn + 0 to save power.

While connecting, Q, W or E blinks blue for Bluetooth slot 1, 2 or 3
respectively. R blinks red for the dongle. The light changes every 500 ms, or
every 200 ms after a three-second Fn + P pairing request. The blink
uses full brightness even with Fn + 0 off or brightness at zero. It
ends on connection, on return to USB or after 30 seconds. The timeout
only stops the indicator. It leaves the radio and RGB settings alone.

Lighting, including the link indicator, stops during Sleep and Stop.
On battery, a cached gauge reading
of 20% or less blanks the LEDs except while checking the gauge. Cable power or a reading above 20%
restores the selected effect if lighting is enabled. These transitions
leave saved settings alone. With USB selected, lighting requires an
active, configured bus. The matrix uses direct scanning while PWM is off.

Wireless lighting, the dongle connection indicator and a full-scale
Fn + B reading were verified on revision 2101 with the PQP keymap.
Low-battery blanking and automatic restoration still need a hardware test.

| Shortcut | Action |
| --- | --- |
| Fn + 0 | Toggle background lighting |
| Fn + Up or Down | Increase or decrease brightness |
| Fn + Left or Right | Slow down or speed up the effect |
| Fn + Scroll Lock or Home | Next effect |
| Fn + End | Previous effect |
| Fn + Page Up or Pause | Increase hue |
| Fn + Page Down | Decrease hue |

The controls and PQP follow the [RGB Matrix effect order](../../../quantum/rgb_matrix/animations/rgb_matrix_effects.inc),
skipping effects disabled in the build. SDCC builds have four modes.
Both boards have 52 on mcc51, including Dual Beacon, Typing Heatmap and Solid Reactive
Multinexus. Per Key Slot is mode 51 and Held Keys is mode 52. On first setup or a
settings reset the slot editor loads the same three patterns as the
R87 Pro.

The saved mode is a number. After changing the set of effects, you may
need to select your preferred effect again. Slot colors are stored separately.

| Slot | Colour | Keys |
| --- | --- | --- |
| Fn + 1 | Green | Esc, WASD, arrows |
| Fn + 2 | Red | F1–F3, 1–5, Tab, QWER, ASDG, left Shift, B, left Ctrl and left Alt |
| Fn + 3 | Blue | Esc, 1–7, QWERT, ASDFG, C and V |

Selecting a slot shows its saved pattern. If a saved PQP keymap predates
the clear shortcut, bind `RM_CLR` on the Windows and Mac Fn layers in
the configurator.
Existing slots, including deliberately blank ones, survive
a firmware update that preserves the settings journal.

If brightness is zero, increase it with Fn + Up. RGB Matrix saves
settings in the same journal as radio preferences. Allow a second
after the last change before removing power. A full application flash
replaces this journal.

Use `RM_*` keycodes for lighting controls. This keymap disables the
legacy shared underglow controls to save flash.

The build derives the LED positions, flags and PWM routing from
`info.json`. Each LED maps to one GRB triple in a drive
slot. The column order lives in `TRIPLES` in `generate_tables.py`.
Both the 363-byte `g_led_config` and the 87-byte routing table stay in
flash. The driver scales each channel to 0–96 PWM ticks.
For the default RGB Matrix center, mcc51 builds store 87-byte tables
for rings, spirals and pinwheels.
The renderer reads these phases from flash instead of recomputing
distances and angles for every frame.

The renderer processes up to six keys per pass and publishes complete
frames. Breathing computes one color per pass. The horizontal rainbow
uses a direct loop on SDCC. Lighting refresh and switch scanning run
independently of the animation frame rate.

PWM0 refreshes 17 active-low LED drives and one idle slot at about 250
frames per second. The switches share the drive pins. During the first
53 µs of each slot, all LEDs are dark. The scanner reads four consecutive
drives twice each in that window. Its cursor continues through the idle
slot and across frame boundaries, giving each switch about 1,050 samples
per second in simulation. The interrupt then selects the current LED
drive and loads the comparators for the next slot.

P1, P2 and P3 each drive two GRB triples.
The last two sense columns use P3.3–5 and P3.0–2 in that order. The
renderer and interrupt share two frames. Only the idle slot can switch
the displayed frame. The first pixel edit after a swap copies the visible
image into the other frame so partial effects retain untouched LEDs.
A full clear skips the copy. If another edit arrives before a swap, it
continues in the unpublished frame and the next flush publishes the
combined changes. The renderer never waits for a stalled PWM clock.
If PWM stops, direct scanning takes over after 16 ms. A settings write
pauses lighting so the flash stall cannot hold one drive active.

### Battery and standby

Hold Fn + B for the radio gauge. Each green key from 1 through 0
represents 10%. At 20% or less the bars turn red. A red B means zero,
a blue B means no reading (including USB mode). The gauge temporarily
overrides the effect, link blink and low-battery blanking, even at zero
brightness. Release B to restore the previous lighting.

The wireless keymap enables PQMK's battery and low-power tasks. The radio
reports a coarse gauge in ten steps. The driver accepts valid replies for
the selected link, including while searching. Until the first reading,
`battery_has_sample()` is false and PQP reports unknown. Legacy callers of
`battery_get_percent()` see 100% in the meantime. The core retains the last
valid reading on USB or when the radio is unavailable.
Treat this as a gauge estimate. Only a valid current reading can shorten the
idle timeout. No charging pins or low-voltage cutoff are controlled here.

| On battery, all keys released | Action |
| --- | --- |
| 60 seconds idle | Sleep between scans, keep the radio connected and poll its status at 1 Hz |
| 5 minutes idle | Stop Timer 2 and the PLL, then enter hardware power-down |
| 20% or less | Request power-down after 30 seconds idle instead |

Cable power (P4.4 on the Sink87G, P7.5 on the Tri-Mode) or recent USB
bus activity inhibits both stages. In sleep, a
matrix interrupt ends CPU idle immediately. Timer 2 wakes the CPU after
at most 8.192 ms to run the next scan and service the watchdog.

Stop arms all six matrix inputs on INT4 with all 17 drives low. The
suspended USB controller can wake the CPU on bus activity. The switches on P5.5 and P5.6
have no matrix interrupts. A switch change during entry cancels power-down,
but after entry a switch change alone cannot wake the CPU. Press a key
or connect a USB data cable. A charge-only cable may not wake the board.

With the dongle online, Stop leaves the radio to time out on its own.
Revision 2101 drew less current this way in a USB-powered lab test.
Switching to USB or entering Stop while searching still sends `CMD_IDLE`.

If the dongle was online before stop, the driver buffers up to 15 ordinary
taps for two seconds while it reconnects. A very short wake tap can still
end before the matrix resumes scanning. A sense line alone cannot identify
the pressed key.

**Experimental on revision 2101.** Buffered typing after extended idle
worked on hardware with the earlier polling implementation. The interrupt
paths have been tested with synthetic events in s51. Check typing after
one and five minutes on battery, USB wake and current draw on hardware.
See the [SH68F90 manual](https://www.32mcu.com/pdf/PDF_24/SH68F90%20CV1.0.pdf#page=90)
for power modes and watchdog and pin configuration constraints.

## Clock and radio timing

The startup and radio code use the same delay loop found at `0xa809`
in the Tri-Mode and `0x50d4` in the Sink87G. Each iteration services the
watchdog and executes 23 NOPs plus the 16-bit loop control. The counts
below are **iterations**.
The elapsed time depends on the active clock. Ordinary PQMK waits still
use Timer 2.

| Operation | Tri-Mode iterations | Sink87G iterations |
| --- | ---: | ---: |
| Start oscillator, start PLL, settle after switching clocks | 350, 533, 250 | 350, 533, 250 |
| Write after enabling outputs, lowering WAKE, lowering CS | 1, 3, 10 | 1, 3, 53 |
| Read before lowering WAKE and CS together, then before clocking | 223, 3 | 223, 3 |
| Each low and high SPI clock phase | 2 | 2 |
| Blocking writes, delay per missed ACK × maximum attempts | 30 × 60 | 20 × 100 |

Both boards handle Bluetooth keyboard and media reports asynchronously.
The driver keeps the report queued while waiting up to 10 ms for the
radio to acknowledge it. Scanning continues during that interval.
After three retries the driver backs off for 250 ms. The dongle uses
the blocking timing in the table.

The stock packet writers are at `0x8501` and `0x720b`, respectively.
MOSI stays released during status reads. The simulator checks the startup
iterations, the radio delay arguments, CS and MOSI direction, including one
write with no ACK. The loop uses register bank 1 to keep the cost of saving
registers independent of the caller. Bank switching, argument setup and
surrounding GPIO instructions can affect edge spacing. Confirm absolute
timings with a logic analyzer on the board.

## USB and keymap

All keymaps default to USB NKRO. The USB IDs match each stock keyboard.
The following endpoint layout applies when raw HID is disabled.
Interface 0 provides the 8-byte boot keyboard on EP1. Hosts selecting
boot protocol get six-key rollover. Changing protocol releases held keys.
Interface 1 uses EP2 for PQMK system control (ID 3), consumer control
(ID 4) and NKRO (ID 6). The 32-byte NKRO report contains the ID, a
modifier byte and a 240-bit bitmap. Hosts can enable USB remote wakeup. A nonempty input report on the USB
host then requests one resume pulse during suspend. The controller handles
pulse timing, which still needs a hardware check.
Both keyboard reports accept lock
LED output. Stock vendor feature reports are absent.

The mcc51 wireless keymap adds USB mouse keys on EP2 (ID 2).
Hold Fn and use I/J/K/L for up/left/down/right, U/O for left/right click,
and Y/H to scroll up/down. The BK3632 driver has no mouse transport.

All keymaps use Fn + Win to toggle Windows key lock.
The lock clears on restart. Toggling it never writes to flash.

The two Sink87G indicators work independently of RGB Matrix. Caps
Lock (P0.6) follows the selected host's LED report. Win lock (P0.7)
follows the local toggle. Both are active low on revision 2101 and
go dark during Sleep, Stop or suspend of the selected USB host.
The Caps Lock indicator and the Win lock toggle worked on revision 2101.
The dedicated Win lock LED still needs a separate hardware check.

On the wireless build, Fn + arrows control the lights as
shown on the [keycaps](https://rkgamingstore.com/cdn/shop/files/RK87WirelessTKLMechanicalKeyboard_1.png?v=1762458955&width=1346)
and in the [manual](https://device.report/m/f85d2a7d5c1973ddc81302c8f6e7b46cf0cacfd481c44ef4f75a629835d37276_optim.pdf#page=4).
Builds without lighting retain Fn + Left, Right, Up and Down for Home,
End, Page Up and Page Down. PQMK keeps its host shortcuts and Fn + Esc.

On the mcc51 wireless keymap, Fn + Z or X starts recording
slot 1 or 2. The corresponding key lights red during recording. Release
the chord, type ordinary base-layer keys, then press Fn + C to stop.
Tap Fn + V or N to replay the corresponding slot.
Playback waits for all keys up, advances every 12 ms and stops if you
press another key or switch hosts. Both slots share 64 press/release
events in RAM. Each event uses one byte for the matrix position and
press state. This keymap opts into `DYNAMIC_MACRO_COMPACT` because it
only records ordinary keys and modifiers, with no tap metadata or
encoder events. Recordings disappear at reset and never write flash.

To restore PQMK defaults, hold Fn + Backspace for five seconds and release
Backspace first. Any other key event cancels the request. This guard applies
to `QK_CLEAR_EEPROM` on all keymaps. It invalidates the settings
journal entry and restarts the keyboard, leaving radio bonds alone.

### Function keys

The Tri-Mode uses the same media controls on Windows and Mac.

| Fn combination | Windows | Mac |
| --- | --- | --- |
| F1, F2 | My Computer, browser home | Display brightness down, up |
| F3, F4 | Mail, calculator | Ctrl + Up, Command + D |
| F5, F6 | Media select, stop | Media select, stop |
| F7, F8, F9 | Previous track, play/pause, next track | Previous track, play/pause, next track |
| F10, F11, F12 | Mute, volume down, volume up | Mute, volume down, volume up |

The Sink87G uses the same Mac Fn + F1–F4 as the Tri-Mode. The table
below shows Windows. F5–F12 also apply on Mac.

| Fn combination | Action |
| --- | --- |
| F1, F2, F3, F4 | My Computer, browser home, mail, media select |
| F5, F6, F7, F8 | Previous track, next track, play/pause, stop |
| F9, F10, F11, F12 | Volume up, volume down, mute, calculator |

The wireless keymap also forwards media controls over the radio. NKRO
is USB-only.

## Settings

The 8 KiB settings journal rotates through complete snapshots.

| Keymap | Snapshot size | Snapshots |
| --- | --- | --- |
| Wired or SDCC wireless | 128 bytes | 16 |
| mcc51 wireless or fixed PQP | 400 bytes | 8 |
| Writable PQP | 1,288 bytes | 4 |

**A change in snapshot size resets settings.** Back up the map and
macros before adding the lighting editor or upgrading an older Tri-Mode
build with slots but no radio name fingerprint. On both boards, the
three 87-byte palettes, slot index and padding occupy 264 bytes. The
Bluetooth name fingerprint and alignment take another eight bytes.
A PQP map and macro backup does not include lighting patterns.

Writable PQP borrows the map or macro range directly
during uploads and uses the previous flash snapshot for live reads.
Confirmed uploads are published before reporting success. Ordinary settings
changes trigger a complete snapshot 500 ms
after the last change. Wait at least a second before disconnecting power.
The wireless keymap stores the last wireless channel in the user eeconfig
word. Values 1 through 3 select Bluetooth. On the Sink87G, zero and unknown values select
the dongle. The Tri-Mode selector chooses the radio and an unknown
slot defaults to BT1. Without slots both boards store the fingerprint
in the keyboard eeconfig word.
Selecting the same channel again does not cause a flash write.

The journal occupies 16 sectors of 512 bytes at `0xCE00–0xEDFF`.
Code ends below `0xC000`. The port assumes the Sink87G layout on both
boards, with the boot marker at `0xEE00` and ISP at `0xF000`. Confirm
these boundaries before writing a Tri-Mode board. Each save erases the next group of one, two or four sectors, writes
the generation, settings and CRC-16, then writes a commit byte last.
Startup loads the newest valid record. If programming fails, changes
remain in RAM until power loss or a subsequent successful save.

[Esc Bootmagic](#bootmagic-and-recovery) saves a new record with the
eeconfig marker set to `0xFFFF` (disabled) instead of `0xFEE3` (enabled).
The record has a valid CRC and commit byte. Startup selects it and
initializes defaults. Copying that journal into a firmware update
preserves the reset request. A full padded 60 KiB write without the
journal erases all saved settings, including text macros.

The [SH68F90 manual](https://www.32mcu.com/pdf/PDF_24/SH68F90%20CV1.0.pdf#page=17)
describes the main flash and sector programming in sections 7.3 and 7.4.
On the revision 2101 wireless build, both the default settings and the
Bluetooth name fingerprint survived a power cycle. The 8 KiB journal
matched the first readback byte for byte. Sector wrap and interrupted
writes have been tested in simulation only. Run the host tests from
the firmware root with

```sh
cc -std=c11 -O2 -Wall -Wextra -Werror platforms/mcs51/sh68f90/tests/eeprom.c -o .build/test-sh68f90-eeprom
.build/test-sh68f90-eeprom
cc -std=c11 -O2 -Wall -Wextra -Werror -DEEPROM_SIZE=1016 -DEEPROM_SHADOW_ENABLE platforms/mcs51/sh68f90/tests/eeprom.c -o .build/test-sh68f90-shadow
.build/test-sh68f90-shadow
cc -std=c11 -O2 -Wall -Wextra -Werror -DEEPROM_SIZE=400 platforms/mcs51/sh68f90/tests/eeprom.c -o .build/test-sh68f90-slots
.build/test-sh68f90-slots
cc -std=c11 -O2 -Wall -Wextra -Werror -DEEPROM_SIZE=1288 -DEEPROM_SHADOW_ENABLE platforms/mcs51/sh68f90/tests/eeprom.c -o .build/test-sh68f90-slots-shadow
.build/test-sh68f90-slots-shadow
```

### Testing alternate actions

In a temporary copy of the wireless keymap, replace base Caps and Space
with `LCTL_T(KC_CAPS)` and `LT(1, KC_SPC)`. Replace Z and X with
`OSM(MOD_LSFT)` and `OSL(1)`, and map Fn+A to `KC_B`. Rebuild with mcc51 and run
the Sink87G wireless smoke command with `--actions` instead of the usual
keymap checks. Restore the regular keymap before flashing.

## Limitations

mcc51 supports mod-tap, layer-tap and one-shot keys. The one-shot layer
release runs in a second pass because mcc51 uses static frames.
SDCC builds disable tapping and one-shot actions to save internal stack space. Hardware PWM, battery management,
standby and the physical switches require a wireless build. The main loop polls
USB and a free-running Timer 2. At 24 MHz, the timer must be sampled at
least every 32.768 ms, so avoid blocking code in keyboard hooks.

## Matrix evidence

The Tri-Mode scanner at `0x8401` drives 19 lines. The Sink87G scanner at
`0x6a0c` drives the first 17 and has an idle slot. PQMK scans the active
17 lines, parks the two unused Tri-Mode drives high, waits after
deselecting, and compares two input samples on both boards. PQMK uses its standard global
debounce in place of the Sink87G's stock per-row countdown. Each drive
index is a row. The six active-low inputs P7.0, P7.1, P7.2, P7.3, P5.3
and P5.4 are columns 0 through 5.

| PQMK rows | Drive lines in scan order |
| --- | --- |
| 0–7 | P6.0 through P6.7 |
| 8–11 | P5.0, P5.1, P5.2, P5.7 |
| 12–16 | P4.0, P4.2, P4.3, P4.5, P4.6 |
| 17–18 | Tri-Mode only, P7.4 and P0.5 (unmapped on ANSI TKL) |

The usage tables at `0x93e8` and `0x6d74` agree on all 102 shared
positions, indexed by `6 * row + column`. The Sink87G checks Fn at
`0x54fb`. The following offsets refer to the Tri-Mode firmware.
Its usage table also contains ISO, JIS and keypad positions absent from this layout.
The initialization code at `0x6921` assigns the seven modifiers separately.
The Fn check at `0x6315` reads bit 5 of RAM byte `0x5c`, i.e. row 9, column 5.
The selector is sampled at `0x6d91` and `0x6da4`. P5.6 high selects
Bluetooth and low selects the dongle. The lamp writes around `0x2656`
and `0x272f` use the green and blue channels of two spare triples at
matrix positions [14, 4] and [16, 4]. P0.6/P0.7 remain inputs.

Register names, peripheral addresses and clock assumptions were cross-checked
against [SMK's SH68F90 support](https://github.com/karstx/smk/tree/dbd5c54e7607dfd584da3d4690b6d113925c976a/src/sino51lib/sh68f90).
Before hardware bring-up, confirm the MCU marking, trace the matrix and
power pins, and verify independent recovery with a known-good backup.

## Development builds with raw HID

Enable the bootloader request explicitly for a trusted development host.
Any program with access to the active USB raw HID interface can request
ISP and potentially replace firmware. Leave this option off for distribution.

```sh
pqmk compile -kb royal_kludge/rk87/sink87g_rgb -km wireless -e RAW_HID_BOOTLOADER_ENABLE=yes
python3 keyboards/royal_kludge/rk87/smoke.py sink87g_rgb --wireless
```

With this build running and USB selected (Fn + T), use
`pqmk bootloader --legacy --device 258a:01ff`. The board should echo the command
and enter SinoWealth ISP (`0603:1020`). Esc on a wired cold boot still
works independently of the raw HID option. A wireless host selection
blocks the USB request.

The SH68F90 has two data endpoints. With `RAW_ENABLE` the boot keyboard
moves to EP2 on interface 0. Boot protocol uses eight unnumbered bytes.
Report protocol shares EP2 between 6KRO (ID 1), system, consumer and NKRO.
Interface 1 uses the PQMK vendor usage `ff60:61`. Each raw HID report is
32 bytes. The host writes via HID SET_REPORT on EP0 and reads the reply
in two 16-byte interrupt packets on EP1. The smoke test checks the echo
and stops at the ISP entry point.
