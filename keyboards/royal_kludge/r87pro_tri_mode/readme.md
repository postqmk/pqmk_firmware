# Royal Kludge R87 Pro (tri-mode)

A TKL keyboard with a volume knob and a side light bar, which connects over USB, Bluetooth (three devices) or a 2.4 GHz dongle.

* Keyboard Maintainer: [iksteen](https://github.com/iksteen)
* Hardware Supported: R87 Pro tri-mode PCB (WB32FQ95, Linker wireless module), USB ID `342D:E45C`
* Hardware Availability: [rkgaming.com](https://www.rkgaming.com)

Make example for this keyboard (after setting up your build environment):

    make royal_kludge/r87pro_tri_mode:default

Flashing example for this keyboard:

    make royal_kludge/r87pro_tri_mode:default:flash

See the [build environment setup](https://docs.qmk.fm/#/getting_started_build_tools) and the [make instructions](https://docs.qmk.fm/#/getting_started_make_guide) for more information. Brand new to QMK? Start with our [Complete Newbs Guide](https://docs.qmk.fm/#/newbs).

## Build profiles

The `default` keymap includes wireless, SuperLumi and [PQP](../../../docs/pqp.md)
with five remappable layers. Use Fn + Calculator to confirm changes when
prompted. Use `static` for a fixed keymap with wireless and SuperLumi.

If you're upgrading from VIA, [back up your keymap](../../../docs/pqp.md#preserving-a-keymap)
before flashing. To build the old five-layer VIA configuration, use
`pqmk compile -kb royal_kludge/r87pro_tri_mode -km static -e VIA_ENABLE=yes -e EXTRAFLAGS=-DDYNAMIC_KEYMAP_LAYER_COUNT=5`.

## Bootloader

Enter the bootloader in 3 ways:

* **Bootmagic reset**: Hold down the Escape key while plugging in the cable. This also clears the settings.
* **Physical reset button**: Hold the reset button on the PCB while plugging in the cable.
* **Keycode in layout**: Press Fn + Right Shift + Escape in the default keymap.

## Default keymap

| Keys                    | Function                                              |
|-------------------------|-------------------------------------------------------|
| Fn + Q / W / E          | Bluetooth device 1 / 2 / 3 (hold 3 s to pair)         |
| Fn + P                  | 2.4 GHz dongle (hold 3 s to pair)                     |
| Fn + A / S              | Windows / macOS layout                                |
| Fn + Left GUI           | Lock the Windows key                                  |
| Fn + Enter (hold)       | Show the battery level on the number row (wireless)   |
| Fn + Space (hold 3 s)   | Reset all settings                                    |
| Fn + B                  | Toggle NKRO                                           |
| Fn + Backspace          | Toggle the key lighting                               |
| Fn + PrtSc / ScrLk      | Edit custom lighting / next lighting effect           |
| Fn + Ins / Home         | Next side light preset / next hue                     |
| Fn + 1 / 2 / 3          | Custom per-key lighting slot 1 / 2 / 3                |
| Fn + arrows             | Lighting brightness and speed                         |

The connection mode switch on the back selects USB, Bluetooth or 2.4 GHz. The Bluetooth device keys are the standard `BT_PRF1`–`BT_PRF3` keycodes, which only work with the switch on Bluetooth; `BT_NEXT`, `BT_PREV` and `BT_UNPR` work too.

The [RGB Matrix slot editor](../../../docs/features/rgb_matrix.md#per-key-slots)
uses `RM_SLT1` through `RM_SLT3`, `RM_EDIT` and `RM_CLR`. With lighting on,
select a slot and press Fn + PrtSc to edit its existing pattern. Tap keys
to cycle their colours. Fn + R clears the pattern only while editing.
Press Fn + PrtSc again to save. Caps and Win lock blink while editing.
If you have a saved keymap, bind `RM_CLR` on its Fn layer to add the shortcut.
The original factory patterns, storage layout and saved
`REC_SL1` through `REC_TOG` bindings remain supported.

The battery overlay shows ten dim amber keys until the first valid reading.
The bar then shows the last known charge in green at 30% or above and red
below 30%. The overlay pauses while you edit a custom lighting slot.
