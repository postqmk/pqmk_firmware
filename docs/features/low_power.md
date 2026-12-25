# Low Power

::: warning Proposal
This page describes a design that is only partly implemented. Names and behaviour may change; see [Open Questions](#open-questions).

Implemented so far: everything except slower scanning in `LOW_POWER_SLEEP` and `QK_SLEEP`. `LOW_POWER_STOP` and `LOW_POWER_OFF` are supported on WB32 only; elsewhere requests for them go to `LOW_POWER_SLEEP`. USB suspend is handled on ChibiOS only.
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

While the active host is USB and configured, the keyboard is powered by the computer, so it doesn't sleep on idle. It still sleeps when the computer suspends USB. With `USB_VBUS_PIN`, a keyboard on the USB host without a cable runs on its battery, and sleeps and stops on idle like on a wireless host; QMK's USB driver stops before the MCU does, and starts again when it wakes. Make `USB_VBUS_PIN` a [wake pin](#wake-sources) on its rising edge too, or plugging the cable in won't wake a stopped MCU.

Before stopping the MCU, QMK waits until the host the keyboard went to sleep on no longer reports being [busy](#hosts), for at most `LOW_POWER_BUSY_TIMEOUT`.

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
|`LOW_POWER_CHECK_TIME`    |`200`    |How long to keep running after a wake-up that didn't wake the keyboard, in milliseconds|
|`LOW_POWER_MAX_WAKE_PINS` |`8`      |How many pins can be registered with `low_power_wake_pin()`    |
|`LOW_POWER_SLEEP_SCAN_INTERVAL`|`10`|Matrix scan interval in `LOW_POWER_SLEEP`, in milliseconds     |

## Wake Sources {#wake-sources}

Registered pins wake the keyboard at every level. In `LOW_POWER_SLEEP`, QMK polls them; in `LOW_POWER_STOP` and `LOW_POWER_OFF`, only they and the matrix wake the MCU. The matrix registers itself: QMK drives one side of the matrix and wakes on any key, based on `MATRIX_ROW_PINS`, `MATRIX_COL_PINS` and `DIODE_DIRECTION`. Keyboards with a [custom matrix](../custom_matrix) implement `low_power_matrix_arm()` instead.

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
|`LOW_POWER_WAKE_CHECK` |Ask `low_power_wake_check_kb(pin)` whether to wake up; by default it returns `false`. Then the MCU runs for `LOW_POWER_CHECK_TIME`, e.g. for a driver to read what arrived and call `connection_host_suspended()` or `low_power_wakeup()`, and stops again. A key in that time wakes the keyboard. For lines that aren't always a reason to wake, such as a module's UART RX. Not polled in `LOW_POWER_SLEEP`, where the pin's owner is running and can call `low_power_wakeup()` itself|

The matrix doesn't wake the keyboard from `LOW_POWER_OFF`.

While stopped, a wake pin in its alternate function, such as UART RX, is switched to an input, and back afterwards. Any wake-up that wakes the keyboard restarts the idle timers.

## Hosts {#hosts}

Hosts take part through their `host_driver_t`:

|Callback    |Required|Description                                                                     |
|------------|--------|--------------------------------------------------------------------------------|
|`busy`      |No      |Return whether the host still has work in flight, e.g. messages to a module      |
|`low_power` |No      |Called on the host the keyboard went to sleep on when the level changes, including the return to `LOW_POWER_ACTIVE`, e.g. to put a radio into its own low power mode|
|`wake_host` |No      |Called on a key press while the host's computer is asleep, e.g. USB remote wakeup|

A host reports its computer going to sleep and waking with `connection_host_suspended(host, suspended)`. QMK's USB driver does this itself; a wireless driver calls it when its dongle reports the computer's state. Only the active host's state matters: when it's suspended, the keyboard goes to `LOW_POWER_SLEEP`, and a key press calls its `wake_host`. Hosts without one, like the Linker driver's, still send the key, and their dongle wakes the computer from that. When the computer resumes, or another host becomes active, the keyboard wakes up. If the host still reports the computer asleep `LOW_POWER_WAKE_HOST_TIMEOUT` after a key first asked it to wake, the keyboard wakes anyway and clears the host's suspended state: some dongles report a suspend without a matching resume, e.g. around the USB reset when the OS takes over after waking.

This replaces [`USB_SUSPEND_NONBLOCKING`](wireless#usb-suspend): with `LOW_POWER_ENABLE`, USB suspend is handled without blocking.

## Callbacks

|Function                                   |Description                                                            |
|-------------------------------------------|-----------------------------------------------------------------------|
|`low_power_enter_kb(level)`, `_user(level)`|Called after the keyboard entered a deeper level; going from `LOW_POWER_ACTIVE` to `LOW_POWER_STOP` calls it for `LOW_POWER_SLEEP`, then `LOW_POWER_STOP`|
|`low_power_exit_kb(level, reason)`, `_user(level, reason)`|Called after the keyboard left `level` for a shallower one; `reason` says what woke it|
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

### WB32 System Tick {#wb32-system-tick}

WB32 keyboards run ChibiOS's system tick tickless: one of the MCU's timers interrupts only when something is due, instead of 100,000 times a second. On the R87 Pro the periodic tick took 23% of the CPU; the tickless one takes nothing measurable. Time has a resolution of 100 µs (`CH_CFG_ST_FREQUENCY 10000`). `wait_us()` doesn't depend on it.

The tick uses TIM2. A keyboard that needs TIM2 for something else has two options:

- move the tick to TIM3 or TIM4 by redefining `WB32_ST_USE_TIMER` as `3` or `4` in its `mcuconf.h`;
- go back to a periodic tick, at 10 kHz, with `#define CH_CFG_ST_TIMEDELTA 0` in its own `chconf.h`, before the `#include_next <chconf.h>`.

The timers are 16 bits wide, so the tick counter wraps every 6.5 seconds. `timer_read32()` extends it, as it does for other MCUs with 16-bit timers.

`platform_low_power_stop()` pauses the tick while the MCU is stopped and switches the timer's clock back on afterwards, so time stands still while the MCU is stopped, as it did with the periodic tick.

## Open Questions {#open-questions}

- **Waking from `LOW_POWER_OFF`:** resume, as from `LOW_POWER_STOP`, or reset the MCU? Resetting is simpler and more robust after an empty battery, but loses unsaved state such as the active layer.
- **Scanning in `LOW_POWER_SLEEP`:** a slower scan saves power, but may delay or miss the first key press. Some MCUs can sleep between scans; others can't usefully.
- **Idle sleep on USB:** on a configured USB host it saves nothing but lighting, which `RGB_MATRIX_TIMEOUT` and the like already cover. Should it apply at all?
- **Inhibiting:** is one counter enough, or does each user need its own?
- **Platforms:** which after WB32? STM32 stop modes differ per family; RP2040 dormant mode only wakes on GPIO or an external clock.
- **Split keyboards:** how the half without a host follows the other half.

### Optional idle policies

Define these in `config.h` on boards that need them. Explicit power
requests take priority over the automatic idle rules.

* `LOW_POWER_INHIBIT_ON_USB` keeps the keyboard awake whenever VBUS is
  present, even while using a wireless host. It requires cable detection.
* `LOW_POWER_KEEP_AWAKE_WHILE_HELD` prevents automatic Sleep and Stop
  while keys are held, even when the last input change was long ago.
* `LOW_POWER_LOW_BATTERY_TIMEOUT` (ms) and `LOW_POWER_LOW_BATTERY_PERCENT`
  allow early Stop on battery after inactivity. This uses a fresh driver
  sample on each eligible pass. Use it with a cheap, nonblocking gauge
  that reports `BATTERY_PERCENT_UNKNOWN` when unavailable.
* `LOW_POWER_IDLE_ON_SLEEP` lets a platform implementing
  `platform_low_power_idle()` wait for an interrupt between Sleep scans.
