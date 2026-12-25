# Wireless / Bluetooth

::: danger Incomplete
The wireless support in QMK is currently incomplete, and no further wireless keyboards will be added until the wireless code is refactored.
:::

## Connection Hosts

With `CONNECTION_ENABLE = yes`, QMK keeps a list of hosts it can send reports to, and sends to one of them at a time. USB is always available, and Bluetooth is when `BLUETOOTH_ENABLE = yes` (which also turns on `CONNECTION_ENABLE`). Keyboards can make more hosts available, such as a 2.4GHz dongle.

The chosen host is saved in EEPROM. `CONNECTION_HOST_AUTO`, the default (see `CONNECTION_HOST_DEFAULT`), picks the first available host that reports being connected: USB, then Bluetooth, then keyboard-registered hosts in the order they were registered.

|Function                                     |Description                                                            |
|---------------------------------------------|-----------------------------------------------------------------------|
|`connection_set_host(host)`                  |Switch to a host and save the choice; unavailable hosts are ignored     |
|`connection_set_host_noeeprom(host)`         |Switch to a host without saving, e.g. to follow a hardware mode switch  |
|`connection_next_host()`, `connection_prev_host()`|Cycle through `CONNECTION_HOST_AUTO` and the available hosts      |
|`connection_get_host()`                      |The host reports go to, with `CONNECTION_HOST_AUTO` resolved            |
|`connection_host_is_available(host)`         |Whether this firmware provides a host                                   |
|`connection_register_host(host, driver)`     |Make a host available, see below                                        |

### Adding a Host

A host is a `host_driver_t` registered under a host ID. Use a predefined ID (`CONNECTION_HOST_BLUETOOTH` if `BLUETOOTH_ENABLE` isn't used, `CONNECTION_HOST_2P4GHZ`) so the matching keycodes work, or `CONNECTION_HOST_CUSTOM + n` for anything else. Up to `CONNECTION_MAX_HOSTS` (default 4) hosts can be registered.

```c
static host_driver_t dongle_driver = {
    .keyboard_leds = dongle_keyboard_leds,
    .send_keyboard = dongle_send_keyboard,
    .send_nkro     = dongle_send_nkro,
    .send_mouse    = dongle_send_mouse,
    .send_extra    = dongle_send_extra,
    .is_connected  = dongle_is_connected,
    .can_send_nkro = dongle_can_send_nkro,
};

void keyboard_pre_init_kb(void) {
    connection_register_host(CONNECTION_HOST_2P4GHZ, &dongle_driver);
    keyboard_pre_init_user();
}
```

|Callback       |Required|Description                                                                   |
|---------------|--------|------------------------------------------------------------------------------|
|`keyboard_leds`|No      |Return the host's keyboard LED state                                           |
|`send_keyboard`|No      |Send a 6KRO keyboard report                                                    |
|`send_nkro`    |No      |Send an NKRO report                                                            |
|`send_mouse`   |No      |Send a mouse report                                                            |
|`send_extra`   |No      |Send a system or consumer control report                                       |
|`send_raw_hid` |No      |Send a raw HID packet (only with `RAW_ENABLE`)                                 |
|`is_connected` |No      |Return whether the host is reachable, for auto-detection; unset means always    |
|`can_send_nkro`|No      |Return whether NKRO reports can be sent; unset uses the USB report protocol     |
|`connect`      |No      |Called when the host becomes the active host, e.g. to start or switch a radio   |
|`disconnect`   |No      |Called when the host stops being the active host                               |
|`profile_count`|No      |Number of profiles (pairing slots), see below                                   |
|`get_profile`  |No      |Return the current profile, numbered from 0                                    |
|`set_profile`  |No      |Switch to a profile                                                            |
|`unpair`       |No      |Forget the pairing of the current profile                                       |

Reports of a type the driver doesn't handle are dropped.

When the active host changes, QMK releases all keys on the old host, then calls the old driver's `disconnect` and `host_disconnect_active_driver_user()`/`_kb()` with the old host. It then makes the new host active and calls the new driver's `connect` and `host_connect_active_driver_user()`/`_kb()` with the new host. Keyboards can use the hooks to manage hosts they don't provide the driver for.

USB is the active host at startup, because QMK starts it before anything else. If the keyboard then selects another host, for example from a mode switch in `keyboard_post_init_kb()`, the first change is from USB to that host.

### Stopping USB {#stopping-usb}

By default USB keeps running while another host is active, so the computer still sees the keyboard, but nothing is sent. On ChibiOS, add this to `config.h` to drop off the bus instead:

```c
#define USB_STOP_WHEN_INACTIVE
```

The USB host's driver then stops USB when another host becomes active, and restarts it when USB becomes active again. This includes booting straight into another host. While the selected host is `CONNECTION_HOST_AUTO`, USB keeps running, because auto-detection needs it to notice a cable being plugged in. Use this option with an explicitly selected host, for example a keyboard with a mode switch.

### USB Suspend {#usb-suspend}

When the computer suspends USB, QMK normally powers the keyboard down and waits in a loop until the computer resumes or a key wakes it. Nothing else runs meanwhile: not a mode switch, a wireless module or a battery task. That's why `BLUETOOTH_ENABLE` turns the loop off with `NO_USB_STARTUP_CHECK`, but then the keyboard doesn't power down at all.

On ChibiOS, add this to `config.h` to handle USB suspend without blocking:

```c
#define USB_SUSPEND_NONBLOCKING
```

The keyboard then powers down while USB is the active host and suspended, and keeps running its tasks. A key press wakes the computer if it allows remote wakeup. The keyboard wakes up again when the computer resumes, or when another host becomes active (e.g. the mode switch is set to Bluetooth while the computer sleeps). This replaces the loop, whether or not `NO_USB_STARTUP_CHECK` is set.

### Profiles

A host can have several profiles, for example a Bluetooth module that remembers three paired devices. Set `profile_count`, `get_profile` and `set_profile` in its driver, and optionally `unpair`. The `QK_BLUETOOTH_PROFILE*` and `QK_BLUETOOTH_UNPAIR` keycodes act on the `CONNECTION_HOST_BLUETOOTH` host, whether or not it is active; other hosts' profiles can be changed with `connection_set_profile(host, profile)`, `connection_next_profile(host)`, `connection_prev_profile(host)` and `connection_unpair(host)`. The driver is responsible for remembering the profile across restarts if needed.

## BK3632-compatible SPI modules

This experimental driver implements the radio protocol observed in Royal Kludge RK87 update 2149
and Sink87G RGB revision 2101.
Compatibility depends on the firmware already running on the radio. Check the command format,
timing and pin directions for each board, even if the package is marked BK3632.
PQMK uses the module's installed firmware and does not replace it.

Select the driver in `rules.mk`. It enables connection hosts and registers Bluetooth and 2.4 GHz
when `bk3632_init()` runs. Leave `BLUETOOTH_ENABLE` off so the Bluetooth host is available.
Reserve two slots in `CONNECTION_MAX_HOSTS`. For boards that only use the dongle, define
`BK3632_DONGLE_ONLY` in `config.h` to register just the 2.4 GHz host and use one slot.

```make
WIRELESS_DRIVER = bk3632
```

With PQMK GPIO, define these pins in `config.h`. These example pin numbers are for illustration.

```c
#define BK3632_SCK_PIN  B1
#define BK3632_MOSI_PIN B2
#define BK3632_MISO_PIN B3
#define BK3632_CS_PIN   B4
#define BK3632_WAKE_PIN B5
#define BK3632_ACK_PIN  D7
```

The software SPI transport drives WAKE and CS low in sequence, clocks bytes MSB first,
then releases the outputs and checks for a transition on ACK. If your platform needs
direct port access, define `BK3632_CUSTOM_PINS` and supply `bk3632_pins.h` as on the
[RK87 family](../../keyboards/royal_kludge/rk87/bk3632_pins.h). The defaults for
`BK3632_CS_DELAY`, `BK3632_ACK_ATTEMPTS` and `BK3632_ACK_DELAY` are 10, 60 and 30.
Delays use microseconds with generic GPIO or the custom header's `BK_DELAY` unit.
To replace the entire transport, use `BK3632_TRANSPORT = custom` in `rules.mk`
and implement the transport functions declared in `bk3632.h`. A status read
must allow time for the response and return four bytes.

On radios with delayed Bluetooth acknowledgements, set `BK3632_BT_ACK_MS`
in `config.h` (10 on the Sink87G RGB). The driver checks ACK in housekeeping
while scanning continues. It sends the next report as soon as the radio
acknowledges the current one. After three retries it backs off for 250 ms.
A malformed status reply pauses delivery for a single recheck after 4 ms.
A confirmed disconnect or profile change discards pending reports.
The dongle and radio setup commands keep their synchronous timing.

This option requires two additional hooks for a custom transport.
`bk3632_transport_start()` saves the initial ACK level and sends one packet.
`bk3632_transport_acked()` checks for the transition without starting another
transfer. Leave `BK3632_BT_ACK_MS` undefined for a synchronous transport.

PQMK registers the radio before keyboard post-init and services it during
housekeeping. Set `BATTERY_ENABLE = yes` and `BATTERY_DRIVER = bk3632` to
use the module's gauge. For two fixed discovery names set `BK3632_NAMES`
to a JSON file with `ble` and `classic` strings. The build computes their
fingerprint. A name overridden in config.h uses the runtime fingerprint.

Use `OU_USB`, `OU_BT` and `OU_2P4G` to select the host. `BT_PRF1` through `BT_PRF3`
select a Bluetooth slot. To follow a physical switch, call `connection_set_host_noeeprom()`.
Call `connection_pair(connection_get_host())` on a deliberate user action to pair the active wireless slot.
The driver does not implement bond deletion.

To set Bluetooth discovery names, define either or both names in `config.h`.
Each string must contain 1 to 26 bytes. The module may impose a shorter
limit. The Sink87G uses these settings.

```c
#define BK3632_NAME_BLE "Sink87G BLE"
#define BK3632_NAME_CLASSIC "Sink87G Classic"
#define BK3632_NAME_EECONFIG
```

With persistent EEPROM, `BK3632_NAME_EECONFIG` reserves the 32-bit
keyboard eeconfig word by default. If another feature uses that word,
set `BK3632_NAME_EECONFIG_OFFSET` to the byte offset of four unused
bytes in the keyboard datablock (`EECONFIG_KB_DATA_SIZE`).
The driver saves a fingerprint of the selectors, lengths and name
bytes after the radio acknowledges all configured names. A matching
fingerprint skips setup entirely. This records the last acknowledged
configuration. The module has no known command to read back its names.
Reset eeconfig if the radio is replaced or reset independently.

Without a matching fingerprint, the first Bluetooth selection after boot
wakes the radio, sends the configured names (BLE first), then selects
the slot. The driver leaves 150 ms between commands without blocking
scans. With both names configured this adds 450 ms on that occasion.

The radio can store names across power cycles. The driver attempts each
name at most once per boot, even if an acknowledgement is missing.
Switching to USB or the dongle cancels the pending selection. The next
Bluetooth selection resumes with any unsent name. USB and dongle-only
sessions never send names.

The driver waits for a valid status reply identifying the selected link before forwarding
keystrokes. Typing during pairing or an ordinary disconnect is discarded. The basic wireless report
carries modifiers and five ordinary keys. Consumer and system usages are available with
`EXTRAKEY_ENABLE`. Wireless NKRO and mouse reports remain unimplemented.

`bk3632_is_connected()` reports whether the selected wireless link is online.
It reads the driver's cached state without sending a status request.

`bk3632_battery_percent(&percent)` returns true for a valid ten-step battery
reading from the selected link. It leaves the output untouched when unavailable.
The [Sink87G](../../keyboards/royal_kludge/rk87/readme.md#sink87g-battery-and-standby)
uses this with a custom battery driver. With `LOW_POWER_ENABLE`, the radio
driver slows status polling in sleep and requests radio idle at stop by
default. Define `BK3632_SKIP_IDLE_ON_DONGLE_STOP` on boards where the
connected 2.4 GHz radio draws less current when left to idle on its own.
USB handoff, Bluetooth and a searching dongle still use `CMD_IDLE`.

On wake the driver reselects the link without pairing. If the dongle was online
at stop, the driver checks immediately after selection and every 20 ms
while waiting for reconnection. It queues up to 30 keyboard and extra
reports behind two all-up reports for up to two seconds. Only a valid
connected reply for the selected slot lets the queue drain. Pairing,
a host change, a conflicting radio status or timeout discards the burst.
Use `make test:bk3632` to run the transport-independent tests.

## Linker Wireless Module

The Linker module, found in many tri-mode keyboards, does Bluetooth and 2.4 GHz over a UART. To use it, add this to `rules.mk`:

```make
WIRELESS_DRIVER = linker
```

Then configure the UART in `config.h`, e.g. `UART_DRIVER`, `UART_TX_PIN` and `UART_RX_PIN`.

The driver registers two [connection hosts](#connection-hosts):

- **Bluetooth**, with one [profile](#profiles) per device the module remembers.
- **2.4 GHz**, for the module's dongle.

Both hosts support unpairing, each while it is the active host: the module can only pair the device it is switched to, so unpairing the other host does nothing. Raw HID (e.g. VIA) works over the 2.4 GHz dongle too, but not over Bluetooth, because the module's Bluetooth HID descriptor has no raw interface. The module goes idle when neither host is active.

The keyboard drives the module:

```c
void keyboard_post_init_kb(void) {
    linker_init(saved_bt_profile); // registers the hosts
    defer_exec(100, module_boot, NULL); // give the module time to boot, then call linker_start()
    keyboard_post_init_user();
}

void housekeeping_task_kb(void) {
    linker_task();
    housekeeping_task_user();
}
```

|Function                           |Description                                                                 |
|-----------------------------------|----------------------------------------------------------------------------|
|`linker_init(bt_profile)`          |Register the hosts, starting on the given Bluetooth profile                 |
|`linker_start()`                   |The module has booted: switch it to the active host                         |
|`linker_task()`                    |Talk to the module                                                          |
|`linker_reconnect()`               |Ask the module to reconnect, e.g. after waking up                           |
|`linker_is_active()`               |Whether a wireless host is active                                           |
|`linker_is_pairing()`              |Whether the module is pairing                                               |
|`linker_bt_profile_changed_kb(n)`  |Callback when the Bluetooth profile changes, e.g. to save it                |

The module also measures the battery: with `BATTERY_DRIVER = custom`, return `*md_getp_bat()` from `battery_driver_sample_percent()`.

|Define                    |Default                    |Description                                       |
|--------------------------|---------------------------|--------------------------------------------------|
|`LINKER_BT_PROFILES`      |`3`                        |Number of Bluetooth profiles, at most 5           |
|`MD_BAUD_RATE`            |`115200`                   |UART baud rate                                    |
|`MD_BT1_NAME`…`MD_BT5_NAME`|`PRODUCT " BT1"`…         |Bluetooth name of each profile                    |
|`MD_DONGLE_MANUFACTURER`  |`MANUFACTURER`             |Manufacturer string the dongle reports when paired|
|`MD_DONGLE_PRODUCT`       |`PRODUCT " Dongle"`        |Product string the dongle reports when paired     |

The dongle's strings can be 22 characters at most; a longer one fails the build. The dongle takes them on when it is paired.

## Bluetooth Known Supported Hardware

Currently Bluetooth support is limited to AVR based chips. For Bluetooth 2.1, QMK has support for RN-42 modules. For more recent BLE protocols, currently only the Adafruit Bluefruit SPI Friend is directly supported. BLE is needed to connect to iOS devices. Note iOS does not support mouse input.

|Board                                                           |Bluetooth Protocol  |Connection Type|rules.mk                         |Bluetooth Chip|
|----------------------------------------------------------------|--------------------|---------------|---------------------------------|--------------|
|Roving Networks RN-42 (Sparkfun Bluesmirf)                      |Bluetooth Classic   |UART           |`BLUETOOTH_DRIVER = rn42`        |RN-42         |
|[Bluefruit LE SPI Friend](https://www.adafruit.com/product/2633)|Bluetooth Low Energy|SPI            |`BLUETOOTH_DRIVER = bluefruit_le`|nRF51822      |

Not Supported Yet but possible:
* [Bluefruit LE UART Friend](https://www.adafruit.com/product/2479). [Possible tmk implementation found in](https://github.com/tmk/tmk_keyboard/issues/514)
* HC-05 boards flashed with RN-42 firmware. They apparently both use the CSR BC417 Chip. Flashing it with RN-42 firmware gives it HID capability.
* Sparkfun Bluetooth Mate
* HM-13 based boards

### Adafruit BLE SPI Friend
Currently The only bluetooth chipset supported by QMK is the Adafruit Bluefruit SPI Friend. It's a Nordic nRF51822 based chip running Adafruit's custom firmware. Data is transmitted via Adafruit's SDEP over Hardware SPI. The [Feather 32u4 Bluefruit LE](https://www.adafruit.com/product/2829) is supported as it's an AVR mcu connected via SPI to the Nordic BLE chip with Adafruit firmware. If Building a custom board with the SPI friend it would be easiest to just use the pin selection that the 32u4 feather uses but you can change the pins in the config.h options with the following defines:
* `#define BLUEFRUIT_LE_RST_PIN D4`
* `#define BLUEFRUIT_LE_CS_PIN  B4`
* `#define BLUEFRUIT_LE_IRQ_PIN E6`

A Bluefruit UART friend can be converted to an SPI friend, however this [requires](https://github.com/qmk/qmk_firmware/issues/2274) some reflashing and soldering directly to the MDBT40 chip.

<!-- FIXME: Document bluetooth support more completely. -->
## Bluetooth Rules.mk Options

The currently supported Bluetooth chipsets do not support [N-Key Rollover (NKRO)](../reference_glossary#n-key-rollover-nkro), so `rules.mk` must contain `NKRO_ENABLE = no`.

Add the following to your `rules.mk`:

```make
BLUETOOTH_ENABLE = yes
BLUETOOTH_DRIVER = bluefruit_le # or rn42
```

## Bluetooth Keycodes

These select between the [connection hosts](#connection-hosts) a keyboard provides. The profile keycodes do nothing unless the Bluetooth host supports [profiles](#profiles).

| Key                         | Aliases   | Description                                                                                   |
|-----------------------------|-----------|-----------------------------------------------------------------------------------------------|
| `QK_OUTPUT_AUTO`            | `OU_AUTO` | Automatically switch to USB when plugged in, otherwise use wireless                           |
| `QK_OUTPUT_NEXT`            | `OU_NEXT` | Cycle forwards through auto and the available hosts                                           |
| `QK_OUTPUT_PREV`            | `OU_PREV` | Cycle backwards through auto and the available hosts                                          |
| `QK_OUTPUT_NONE`            | `OU_NONE` | Disable all output                                                                            |
| `QK_OUTPUT_USB`             | `OU_USB`  | Output to USB only                                                                            |
| `QK_OUTPUT_2P4GHZ`          | `OU_2P4G` | Output to 2.4GHz only, if the keyboard provides a 2.4GHz host                                 |
| `QK_OUTPUT_BLUETOOTH`       | `OU_BT`   | Output to Bluetooth only                                                                      |
| `QK_BLUETOOTH_PROFILE_NEXT` | `BT_NEXT` | Move to the next Bluetooth profile                                                            |
| `QK_BLUETOOTH_PROFILE_PREV` | `BT_PREV` | Move to the previous Bluetooth profile                                                        |
| `QK_BLUETOOTH_UNPAIR`       | `BT_UNPR` | Un-pair the current Bluetooth profile                                                         |
| `QK_BLUETOOTH_PROFILE1`     | `BT_PRF1` | Swap to Bluetooth profile #1                                                                  |
| `QK_BLUETOOTH_PROFILE2`     | `BT_PRF2` | Swap to Bluetooth profile #2                                                                  |
| `QK_BLUETOOTH_PROFILE3`     | `BT_PRF3` | Swap to Bluetooth profile #3                                                                  |
| `QK_BLUETOOTH_PROFILE4`     | `BT_PRF4` | Swap to Bluetooth profile #4                                                                  |
| `QK_BLUETOOTH_PROFILE5`     | `BT_PRF5` | Swap to Bluetooth profile #5                                                                  |

### Connection feedback

`connection_get_link_state()` returns the active driver's cached link
state. Drivers can implement `.link_state` to report searching, pairing or
connected independently of automatic host selection. Otherwise the core
uses `.is_connected` when available and reports unknown when absent.

`connection_pair(host)` requests pairing on the active host and returns
false if unsupported or inactive. Drivers that can only forget a bond
and start over continue to use `connection_unpair(host)`.

With RGB Matrix and `CONNECTION_INDICATOR_ENABLE = yes`, call
`connection_indicator_render(led)` from the indicators hook every frame,
passing the selected device LED or `NO_LED`. It blinks blue for Bluetooth
and red for the dongle every 500 ms while searching or 200 ms while
pairing. The return value stays true through dark phases. Set
`CONNECTION_INDICATOR_TIMEOUT` in milliseconds to stop blinking without
stopping the radio. The timeout counts whole phases, up to 255 per attempt.
