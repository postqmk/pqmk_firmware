# Battery

This feature provides the high level abstraction for sampling battery level.

## Usage

To use this driver, add the following to your `rules.mk`:

```make
BATTERY_ENABLE = yes
```

## Basic Configuration {#basic-configuration}

Add the following to your `config.h`:

|Define                    |Default |Description                                       |
|--------------------------|--------|--------------------------------------------------|
|`BATTERY_SAMPLE_INTERVAL` |`30000` |The time between battery samples in milliseconds. |

## Driver Configuration {#driver-configuration}

See the [Battery Driver](../drivers/battery) documentation for more information.

## Functions

### `bool battery_has_sample(void)` {#api-battery-has-sample}

Returns true once the driver has supplied a valid percentage since initialization.
If the driver subsequently loses contact with the battery gauge, the last valid
value remains available. This flag does not indicate how recent the sample is.

### `uint8_t battery_get_percent(void)` {#api-battery-get-percent}

Read the cached battery level.

#### Return Value {#api-battery-get-percent-return}

The last valid percentage (0–100), or 100 before the first valid sample. Check `battery_has_sample()` to distinguish a full battery from an unavailable reading.

## Callbacks

### `void battery_percent_changed_user(uint8_t level)` {#api-battery-percent-changed-user}

User hook called when battery level changed.

### Arguments {#api-battery-percent-changed-user-arguments}

 - `uint8_t level`  
   The battery percentage, in the range 0-100.

---

### `void battery_percent_changed_kb(uint8_t level)` {#api-battery-percent-changed-kb}

Keyboard hook called when battery level changed.

### Arguments {#api-battery-percent-changed-kb-arguments}

 - `uint8_t level`  
   The battery percentage, in the range 0-100.
