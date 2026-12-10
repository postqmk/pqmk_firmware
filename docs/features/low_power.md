# Low Power

::: warning Proposal
This page describes a design that is only partly implemented. Names and behaviour may change; see [Open Questions](#open-questions).

Implemented so far: `LOW_POWER_SLEEP` on idle, on request and while the active host's computer is asleep, waking on input, the active host's computer resuming or another host becoming active; `low_power_inhibit()`/`low_power_release()`; the `wake_host` callback; `connection_host_suspended()`; the enter and exit callbacks; USB suspend on ChibiOS. Not yet: `LOW_POWER_STOP` and `LOW_POWER_OFF` (requests for them go to `LOW_POWER_SLEEP`), wake sources, the `busy` and `low_power` callbacks, slower scanning in `LOW_POWER_SLEEP`, `QK_SLEEP` and `LOW_POWER_STOP_TIMEOUT`.
:::

With `LOW_POWER_ENABLE = yes`, QMK puts the keyboard to sleep when it's idle, when the computer of the active [connection host](wireless#connection-hosts) goes to sleep, or on request, and wakes it on a key press or another wake source. It's meant for battery-powered keyboards, but works on any keyboard.

```make
LOW_POWER_ENABLE = yes
```

## Levels

The keyboard is at one of these levels. Each level does everything the previous one does.

|Level              |What happens                                                                  |Woken by                                   |
|-------------------|------------------------------------------------------------------------------|-------------------------------------------|
|`LOW_POWER_ACTIVE` |Normal operation                                                              |                                           |
|`LOW_POWER_SLEEP`  |`suspend_power_down()`: lighting, backlight, OLED and the like turn off; the matrix is scanned more slowly; all tasks keep running|A key press, a host or driver event|
|`LOW_POWER_STOP`   |The MCU stops                                                                 |A [wake source](#wake-sources)             |
|`LOW_POWER_OFF`    |As `LOW_POWER_STOP`, for an empty battery or a power key                      |Wake sources marked `LOW_POWER_WAKE_OFF`   |

`LOW_POWER_SLEEP` works on every platform. `LOW_POWER_STOP` and `LOW_POWER_OFF` need [platform support](#platform-support); without it, the keyboard goes no deeper than `LOW_POWER_SLEEP`.

## When the Keyboard Sleeps

The keyboard goes to `LOW_POWER_SLEEP`:

- after `LOW_POWER_SLEEP_TIMEOUT` without input, from `last_input_activity_elapsed()`;
- immediately when the active host reports its computer went to sleep (see [Hosts](#hosts)).

After `LOW_POWER_STOP_TIMEOUT` without input, it goes on to `LOW_POWER_STOP`.

While the active host is USB and configured, the keyboard is powered by the computer, so it doesn't sleep on idle. It still sleeps when the computer suspends USB.

Before going a level deeper, QMK waits until no host reports being [busy](#hosts), for at most `LOW_POWER_BUSY_TIMEOUT`.

|Function                        |Description                                                                     |
|--------------------------------|--------------------------------------------------------------------------------|
|`low_power_get_level()`         |The current level                                                               |
|`low_power_request(level)`      |Go to a level now, e.g. `LOW_POWER_OFF` when the battery is empty; levels the platform doesn't support go to the deepest it does|
|`low_power_inhibit()`           |Don't sleep on idle or because the computer is asleep until released, e.g. while pairing; requests still apply|
|`low_power_release()`           |Undo one `low_power_inhibit()`                                                  |
|`low_power_wakeup()`            |Return to `LOW_POWER_ACTIVE`, e.g. from a driver event                          |

The `QK_SLEEP` keycode requests `LOW_POWER_SLEEP`.

|Define                    |Default  |Description                                                     |
|--------------------------|---------|----------------------------------------------------------------|
|`LOW_POWER_SLEEP_TIMEOUT` |`300000` |Idle time in milliseconds before `LOW_POWER_SLEEP`, `0` to disable |
|`LOW_POWER_STOP_TIMEOUT`  |`600000` |Idle time in milliseconds before `LOW_POWER_STOP`, `0` to disable   |
|`LOW_POWER_WAKE_HOST_TIMEOUT`|`3000`|How long after a key asked the sleeping computer to wake up before the keyboard wakes anyway, in milliseconds|
|`LOW_POWER_BUSY_TIMEOUT`  |`500`    |How long to wait for busy hosts, in milliseconds               |
|`LOW_POWER_SLEEP_SCAN_INTERVAL`|`10`|Matrix scan interval in `LOW_POWER_SLEEP`, in milliseconds     |

## Wake Sources {#wake-sources}

In `LOW_POWER_STOP` and `LOW_POWER_OFF` only registered pins wake the keyboard. The matrix registers itself: QMK drives one side of the matrix and wakes on any key, based on `MATRIX_ROW_PINS`, `MATRIX_COL_PINS` and `DIODE_DIRECTION`. Keyboards with a [custom matrix](../custom_matrix) implement `low_power_matrix_arm()` instead.

Register other pins in `keyboard_post_init_kb()`:

```c
void keyboard_post_init_kb(void) {
    low_power_wake_pin(CABLE_DETECT_PIN, LOW_POWER_EDGE_BOTH, LOW_POWER_WAKE_OFF);
    low_power_wake_pin(MODE_SWITCH_PIN, LOW_POWER_EDGE_BOTH, LOW_POWER_WAKE_OFF);
    keyboard_post_init_user();
}
```

|Flag                   |Description                                                                       |
|-----------------------|----------------------------------------------------------------------------------|
|`LOW_POWER_WAKE_OFF`   |Also wake from `LOW_POWER_OFF`                                                    |
|`LOW_POWER_WAKE_CHECK` |Ask `low_power_wake_check_kb(pin)` whether to wake up; if it returns `false`, the keyboard goes straight back to sleep. For lines that aren't always a reason to wake, such as a module's UART RX|

The matrix doesn't wake the keyboard from `LOW_POWER_OFF`.

## Hosts {#hosts}

Hosts take part through their `host_driver_t`:

|Callback    |Required|Description                                                                     |
|------------|--------|--------------------------------------------------------------------------------|
|`busy`      |No      |Return whether the host still has work in flight, e.g. messages to a module      |
|`low_power` |No      |Called when the level changes, e.g. to put a radio into its own low power mode   |
|`wake_host` |No      |Called on a key press while the host's computer is asleep, e.g. USB remote wakeup|

A host reports its computer going to sleep and waking with `connection_host_suspended(host, suspended)`. QMK's USB driver does this itself; a wireless driver calls it when its dongle reports the computer's state. Only the active host's state matters: when it's suspended, the keyboard goes to `LOW_POWER_SLEEP`, and a key press calls its `wake_host`. When the computer resumes, or another host becomes active, the keyboard wakes up. If the host still reports the computer asleep `LOW_POWER_WAKE_HOST_TIMEOUT` after a key first asked it to wake, the keyboard wakes anyway and clears the host's suspended state: some dongles report a suspend without a matching resume, e.g. around the USB reset when the OS takes over after waking.

This replaces [`USB_SUSPEND_NONBLOCKING`](wireless#usb-suspend): with `LOW_POWER_ENABLE`, USB suspend is handled without blocking.

## Callbacks

|Function                                   |Description                                                            |
|-------------------------------------------|-----------------------------------------------------------------------|
|`low_power_enter_kb(level)`, `_user(level)`|Called after the keyboard entered a deeper level                         |
|`low_power_exit_kb(level, reason)`, `_user(level, reason)`|Called after the keyboard returned to `LOW_POWER_ACTIVE` from `level`; `reason` says what woke it|
|`low_power_wake_check_kb(pin)`, `_user(pin)`|See `LOW_POWER_WAKE_CHECK`                                             |

Use them for hardware QMK doesn't know about, such as an LED power switch:

```c
void low_power_enter_kb(low_power_level_t level) {
    if (level >= LOW_POWER_STOP) {
        gpio_write_pin_low(LED_POWER_EN_PIN);
    }
    low_power_enter_user(level);
}

void low_power_exit_kb(low_power_level_t level, low_power_wake_t reason) {
    gpio_write_pin_high(LED_POWER_EN_PIN);
    low_power_exit_user(level, reason);
}
```

|Wake reason              |Description                              |
|-------------------------|-----------------------------------------|
|`LOW_POWER_WAKE_MATRIX`  |A key                                    |
|`LOW_POWER_WAKE_PIN`     |A registered pin, see `low_power_wake_pin_get()`|
|`LOW_POWER_WAKE_HOST`    |The active host's computer resumed, or another host became active|
|`LOW_POWER_WAKE_REQUEST` |`low_power_wakeup()`                     |

## Platform Support {#platform-support}

A platform supports `LOW_POWER_STOP` and `LOW_POWER_OFF` by implementing `platform_low_power_stop()`: arm the registered wake pins, stop the MCU, restore clocks and peripherals, and return what woke it.

|Platform|Deepest level     |
|--------|------------------|
|WB32    |`LOW_POWER_OFF`   |
|Others  |`LOW_POWER_SLEEP` |

## Open Questions {#open-questions}

- **Waking from `LOW_POWER_OFF`:** resume, as from `LOW_POWER_STOP`, or reset the MCU? Resetting is simpler and more robust after an empty battery, but loses unsaved state such as the active layer.
- **Scanning in `LOW_POWER_SLEEP`:** a slower scan saves power, but may delay or miss the first key press. Some MCUs can sleep between scans; others can't usefully.
- **Idle sleep on USB:** on a configured USB host it saves nothing but lighting, which `RGB_MATRIX_TIMEOUT` and the like already cover. Should it apply at all?
- **Inhibiting:** is one counter enough, or does each user need its own?
- **Platforms:** which after WB32? STM32 stop modes differ per family; RP2040 dormant mode only wakes on GPIO or an external clock.
- **Split keyboards:** how the half without a host follows the other half.
