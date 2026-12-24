// Copyright 2024 SDK (@sdk66)
// Copyright 2024 JoyLee (@itarze)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#include QMK_KEYBOARD_H
#include "connection.h"
#include "nvm_eeconfig.h"
#include "rgb_record.h"
#include "side_light.h"
#include "linker.h"
#include "low_power.h"
#include "ws2812.h"

// Default layers of the default keymap: Windows base on 0, macOS base on 2.
#define MAC_BASE_LAYER 2

// Per-key LED indices used as indicators.
#define LED_OS_WIN 22
#define LED_OS_MAC 23
#define LED_DEV_2G4 40
#define LED_DEV_BT3 47
#define LED_DEV_BT2 48
#define LED_DEV_BT1 49
#define LED_BATTERY_LEVEL 52 // 10 LEDs
#define LED_LIMIT 5          // 4 LEDs, flashed at brightness/speed limits
#define LED_PER_KEY_COUNT SIDE_LIGHT_FIRST_LED
#define LED_BATTERY (SIDE_LIGHT_FIRST_LED + 28) // last 5 side LEDs

#define PAIR_HOLD_TIME 3000
#define RESET_HOLD_TIME 3000
#define RECONNECT_TIMEOUT 30000 // also for pairing
#define BATTERY_SHUTDOWN_DELAY 20000
#define CABLE_DEBOUNCE 100
#define CHARGER_FULL_DEBOUNCE 1000
#define CHARGER_SETTLE_TIME 1500 // after plugging in, before showing charging or full
#define CHARGING_FLASH_INTERVAL 90000
#define MODE_SWITCH_SCAN_INTERVAL 50

#define COLOR_OFF ((rgb_t){0x00, 0x00, 0x00})
// Battery LED colours as the stock firmware shows them.
#define COLOR_CHARGING ((rgb_t){0x00, 0x00, 0xFF})
#define COLOR_BATTERY_FULL ((rgb_t){0x00, 0xFF, 0x00})
#define COLOR_BATTERY_UNKNOWN ((rgb_t){0x30, 0x18, 0x00})
#define COLOR_BATTERY_LOW ((rgb_t){0xFF, 0x00, 0x00})

static kb_config_t kb_config;
static bool        wireless_started   = false;
static bool        suspended          = false;
static bool        show_battery_level = false;
static bool        battery_empty      = false; // sleep until the cable is plugged in
static bool        cable_connected    = false;
static bool        battery_full       = false;
static uint32_t    disconnected_since = 0;

static bool is_mac(void) {
    return get_highest_layer(default_layer_state) == MAC_BASE_LAYER;
}

/* Settings */

static void kb_config_save(void) {
    eeconfig_update_kb_datablock(&kb_config, KB_CONFIG_OFFSET, sizeof(kb_config));
}

void eeconfig_init_kb_datablock(void) {
    nvm_eeconfig_init_kb_datablock();
    kb_config = (kb_config_t){.bt_profile = 0, .record_slot = 0};
    kb_config_save();
    rgb_record_write_defaults();
    // A confirmed reset can run without rebooting. Discard any old edit
    // before housekeeping can save it over the new defaults.
    bool was_editing = rgb_record_is_editing();
    rgb_record_init(kb_config.record_slot);
    if (was_editing) led_update_ports(host_keyboard_led_state());
    linker_restore_bt_profile(kb_config.bt_profile);
}

/* Blinking indicators */

typedef struct {
    uint8_t  first;
    uint8_t  last;
    rgb_t    color;
    uint16_t interval;
    uint8_t  phases; // remaining half periods, lit while even
    uint32_t timer;
} blink_t;

static blink_t blinks[6];

static void blink(uint8_t first, uint8_t last, rgb_t color, uint16_t interval, uint8_t times) {
    blink_t *slot = NULL;

    // Restart a blink on the same LEDs, else take a free slot, else the first.
    for (uint8_t i = 0; i < ARRAY_SIZE(blinks) && !slot; i++) {
        if (blinks[i].phases && blinks[i].first == first && blinks[i].last == last) {
            slot = &blinks[i];
        }
    }
    for (uint8_t i = 0; i < ARRAY_SIZE(blinks) && !slot; i++) {
        if (!blinks[i].phases) {
            slot = &blinks[i];
        }
    }
    if (!slot) {
        slot = &blinks[0];
    }

    *slot = (blink_t){.first = first, .last = last, .color = color, .interval = interval, .phases = times * 2, .timer = timer_read32()};
}

static void blink_cancel(uint8_t first, uint8_t last) {
    for (uint8_t i = 0; i < ARRAY_SIZE(blinks); i++) {
        if (blinks[i].first == first && blinks[i].last == last) {
            blinks[i].phases = 0;
        }
    }
}

static void blink_render(void) {
    for (uint8_t i = 0; i < ARRAY_SIZE(blinks); i++) {
        blink_t *b = &blinks[i];

        if (!b->phases) {
            continue;
        }
        if (timer_elapsed32(b->timer) >= b->interval) {
            b->timer = timer_read32();
            if (!--b->phases) {
                continue;
            }
        }

        rgb_t color = (b->phases % 2) ? COLOR_OFF : b->color;
        for (uint8_t led = b->first; led <= b->last; led++) {
            rgb_matrix_set_color(led, color.r, color.g, color.b);
        }
    }
}

static void blink_all(rgb_t color, uint8_t times) {
    blink(0, RGB_MATRIX_LED_COUNT - 1, color, 250, times);
}

static void blink_limit(void) {
    blink(LED_LIMIT, LED_LIMIT + 3, (rgb_t){0xFF, 0xFF, 0xFF}, 250, 3);
}

static bool blink_phase(uint16_t interval) {
    return (timer_read32() / interval) % 2;
}

/* Connection mode switch */

typedef enum {
    MODE_SWITCH_NONE,
    MODE_SWITCH_USB,
    MODE_SWITCH_BT,
    MODE_SWITCH_2G4,
} mode_switch_t;

static mode_switch_t mode_switch_read(void) {
    bool bt  = gpio_read_pin(MODE_SWITCH_BT_PIN);
    bool p2g = gpio_read_pin(MODE_SWITCH_2G4_PIN);

    if (bt && p2g) {
        return MODE_SWITCH_USB;
    }
    if (p2g) {
        return MODE_SWITCH_BT;
    }
    if (bt) {
        return MODE_SWITCH_2G4;
    }
    return MODE_SWITCH_NONE;
}

static connection_host_t mode_switch_host(mode_switch_t position) {
    switch (position) {
        case MODE_SWITCH_USB:
            return CONNECTION_HOST_USB;
        case MODE_SWITCH_BT:
            return CONNECTION_HOST_BLUETOOTH;
        case MODE_SWITCH_2G4:
            return CONNECTION_HOST_2P4GHZ;
        default:
            return connection_get_host();
    }
}

// Device keys only work with the switch in the matching position.
static bool mode_switch_allows(connection_host_t host) {
    mode_switch_t position = mode_switch_read();

    return position == MODE_SWITCH_NONE || mode_switch_host(position) == host;
}

static void mode_switch_task(void) {
    static uint32_t      timer = 0;
    static mode_switch_t last  = MODE_SWITCH_NONE;

    if (timer_elapsed32(timer) < MODE_SWITCH_SCAN_INTERVAL) {
        return;
    }
    timer = timer_read32();

    // Act once two scans agree.
    mode_switch_t position = mode_switch_read();
    bool          stable   = position == last;
    last                   = position;
    if (!stable) {
        return;
    }

    connection_host_t host = mode_switch_host(position);
    if (host != connection_get_host()) {
        connection_set_host_noeeprom(host);
    }
}

static uint32_t wireless_boot(uint32_t trigger_time, void *cb_arg) {
    // Let the module sleep after 30 minutes without a connection.
    md_send_devctrl(MD_SND_CMD_DEVCTRL_SLEEP_BT_EN);
    md_send_devctrl(MD_SND_CMD_DEVCTRL_SLEEP_2G4_EN);

    linker_start();
    wireless_started = true;
    return 0;
}

/* Wireless */

void linker_bt_profile_changed_kb(uint8_t profile) {
    kb_config.bt_profile = profile;
    kb_config_save();
}

static connection_host_t pair_host  = CONNECTION_HOST_NONE;
static deferred_token    pair_token = INVALID_DEFERRED_TOKEN;

static uint32_t pair_device(uint32_t trigger_time, void *cb_arg) {
    pair_token = INVALID_DEFERRED_TOKEN;
    if (mode_switch_allows(pair_host)) {
        connection_unpair(pair_host);
        disconnected_since = 0; // pairing gets its own 30 seconds, not what's left of reconnecting
    }
    return 0;
}

// Tap to switch to a host (and Bluetooth profile), hold to pair it.
static void process_device_key(connection_host_t host, int8_t profile, keyrecord_t *record) {
    cancel_deferred_exec(pair_token);
    pair_token = INVALID_DEFERRED_TOKEN;

    if (!record->event.pressed || !mode_switch_allows(host)) {
        return;
    }

    disconnected_since = 0;

    if (profile >= 0) {
        connection_set_profile(host, profile);
    }
    if (connection_get_host() != host) {
        connection_set_host_noeeprom(host);
    }
    pair_host  = host;
    pair_token = defer_exec(PAIR_HOLD_TIME, pair_device, NULL);
}

// Give up reconnecting or pairing after a while and go to sleep.
static void reconnect_timeout_task(void) {
    bool waiting = *md_getp_state() == MD_STATE_DISCONNECTED || *md_getp_state() == MD_STATE_REJECT || linker_is_pairing();
    if (!linker_is_active() || !waiting || low_power_get_level() != LOW_POWER_ACTIVE) {
        disconnected_since = 0;
        return;
    }

    if (!disconnected_since) {
        disconnected_since = timer_read32();
    } else if (timer_elapsed32(disconnected_since) >= RECONNECT_TIMEOUT) {
        disconnected_since = 0;
        md_send_devctrl(MD_SND_CMD_DEVCTRL_USB); // stop the radio
        low_power_request(LOW_POWER_STOP);
    }
}

static uint8_t device_led(connection_host_t host) {
    static const uint8_t bt_leds[] = {LED_DEV_BT1, LED_DEV_BT2, LED_DEV_BT3};

    switch (host) {
        case CONNECTION_HOST_BLUETOOTH: {
            uint8_t profile = connection_get_profile(host);
            return profile < ARRAY_SIZE(bt_leds) ? bt_leds[profile] : NO_LED;
        }
        case CONNECTION_HOST_2P4GHZ:
            return LED_DEV_2G4;
        default:
            return NO_LED;
    }
}

// Blink the device key until connected: fast while pairing, slow otherwise.
static void connection_indicator_render(void) {
    connection_host_t host = connection_get_host();
    uint8_t           led  = device_led(host);

    if (led == NO_LED || *md_getp_state() == MD_STATE_CONNECTED) {
        return;
    }

    rgb_t color = host == CONNECTION_HOST_2P4GHZ ? (rgb_t){0xFF, 0x00, 0x00} : (rgb_t){0x00, 0x00, 0xFF};
    if (!blink_phase(linker_is_pairing() ? 200 : 500)) {
        color = COLOR_OFF;
    }
    rgb_matrix_set_color(led, color.r, color.g, color.b);
}

/* Battery and charging */

typedef struct {
    bool     state;
    bool     raw;
    uint32_t changed;
} debounce_t;

// Take a pin reading only once it has been stable for the given time.
static bool debounce(debounce_t *d, bool raw, uint16_t time) {
    if (raw != d->raw) {
        d->raw     = raw;
        d->changed = timer_read32();
    } else if (raw != d->state && timer_elapsed32(d->changed) >= time) {
        d->state = raw;
    }
    return d->state;
}

typedef enum {
    CHARGE_IDLE,     // no cable, or settling after plugging in
    CHARGE_CHARGING, // flashing blue now and then
    CHARGE_DONE,     // flashed green, no more flashing until the cable is plugged in again
} charge_state_t;

static void charger_task(void) {
    static uint32_t       report_timer  = 0;
    static debounce_t     cable         = {0};
    static debounce_t     full          = {0};
    static bool           settling      = false; // waiting CHARGER_SETTLE_TIME after plugging in
    static uint32_t       plugged_in    = 0;
    static bool           flashed       = false; // flashed since charging started
    static uint32_t       last_flash    = 0;
    static charge_state_t state         = CHARGE_IDLE;
    bool                  was_connected = cable_connected;

    // The boost converter powers the LEDs from the battery, so it follows the cable right away.
    gpio_write_pin(LED_BOOST_EN_PIN, !gpio_read_pin(CHARGER_CABLE_PIN));

    cable_connected = debounce(&cable, gpio_read_pin(CHARGER_CABLE_PIN), CABLE_DEBOUNCE);
    battery_full    = debounce(&full, gpio_read_pin(CHARGER_FULL_PIN), CHARGER_FULL_DEBOUNCE);

    if (!cable_connected) {
        settling = false;
        state    = CHARGE_IDLE;
    } else if (!was_connected) {
        settling   = true;
        plugged_in = timer_read32();
    }

    // Once the charger has settled after plugging in, flash the battery LEDs blue every CHARGING_FLASH_INTERVAL while
    // charging, then green when full. On USB green flashes once; on a wireless host, where the cable is only there to
    // charge, it repeats every CHARGING_FLASH_INTERVAL. Charging that restarts to top the battery up doesn't flash blue.
    if (settling && timer_elapsed32(plugged_in) >= CHARGER_SETTLE_TIME) {
        settling = false;
        state    = CHARGE_CHARGING;
        flashed  = false;
    }
    if (state == CHARGE_CHARGING) {
        if (battery_full) {
            state      = CHARGE_DONE;
            last_flash = timer_read32();
            blink(LED_BATTERY, LED_BATTERY + 4, COLOR_BATTERY_FULL, 250, 3);
        } else if (!flashed || timer_elapsed32(last_flash) >= CHARGING_FLASH_INTERVAL) {
            flashed    = true;
            last_flash = timer_read32();
            blink(LED_BATTERY, LED_BATTERY + 4, COLOR_CHARGING, 250, 3);
        }
    } else if (state == CHARGE_DONE && connection_get_host() != CONNECTION_HOST_USB && timer_elapsed32(last_flash) >= CHARGING_FLASH_INTERVAL) {
        last_flash = timer_read32();
        blink(LED_BATTERY, LED_BATTERY + 4, COLOR_BATTERY_FULL, 250, 3);
    }

    // The module stops answering once it's told the keyboard is on USB, and nothing would get through.
    if (connection_get_host() != CONNECTION_HOST_USB && (!report_timer || timer_elapsed32(report_timer) > 1000)) {
        report_timer = timer_read32();
        if (!cable_connected) {
            md_send_devctrl(MD_SND_CMD_DEVCTRL_CHARGING_STOP);
        } else if (battery_full) {
            md_send_devctrl(MD_SND_CMD_DEVCTRL_CHARGING_DONE);
        } else {
            md_send_devctrl(MD_SND_CMD_DEVCTRL_CHARGING);
        }
        md_send_devctrl(MD_SND_CMD_DEVCTRL_INQVOL);
    }
}

static void battery_shutdown_task(void) {
    static uint32_t empty_since = 0;

    if (cable_connected) {
        battery_empty = false;
    }
    if (cable_connected || !linker_is_active() || battery_get_percent() > BATTERY_SHUTDOWN_PERCENT) {
        empty_since = 0;
        return;
    }

    if (!empty_since) {
        empty_since = timer_read32();
    } else if (timer_elapsed32(empty_since) > BATTERY_SHUTDOWN_DELAY) {
        empty_since   = 0;
        battery_empty = true;
        // Stop the radio, then switch off until the cable is plugged in. The message is sent before the MCU stops.
        md_send_devctrl(MD_SND_CMD_DEVCTRL_USB);
        low_power_request(LOW_POWER_OFF);
    }
}

// Low battery on battery power: flash the battery LEDs. (Charging and full are flashed by charger_task.)
static void battery_indicator_render(void) {
    if (cable_connected || battery_get_percent() > BATTERY_LOW_PERCENT) {
        return;
    }

    rgb_t color = blink_phase(250) ? COLOR_BATTERY_LOW : COLOR_OFF;
    for (uint8_t i = 0; i < 5; i++) {
        rgb_matrix_set_color(LED_BATTERY + i, color.r, color.g, color.b);
    }
}

// Fn+Enter and PQP share the overlay. Keep the slot visible during edits.
static void battery_level_render(void) {
    if (!show_battery_level || rgb_record_is_editing()) {
        return;
    }

    uint8_t bars  = 10;
    rgb_t   color = COLOR_BATTERY_UNKNOWN;
    if (battery_has_sample()) {
        uint8_t percent = battery_get_percent();
        bars            = MAX(1, percent / 10);
        color           = percent >= 30 ? (rgb_t){0x00, 0x96, 0x00} : (rgb_t){0x96, 0x00, 0x00};
    }

    for (uint8_t i = 0; i < LED_PER_KEY_COUNT; i++) {
        rgb_matrix_set_color(i, 0, 0, 0);
    }
    for (uint8_t i = 0; i < bars; i++) {
        rgb_matrix_set_color(LED_BATTERY_LEVEL + i, color.r, color.g, color.b);
    }
}

/* Lock indicators */

static void lock_led_task(void) {
    if (suspended) {
        return;
    }

    if (rgb_record_is_editing()) {
        // Caps Lock and Win lock LEDs flash together while editing a lighting slot.
        bool on = blink_phase(250);
        gpio_write_pin(LED_CAPS_LOCK_PIN, on);
        gpio_write_pin(WIN_LOCK_LED_PIN, on);
    } else {
        gpio_write_pin(WIN_LOCK_LED_PIN, keymap_config.no_gui && !is_mac());
    }
}

bool led_update_kb(led_t led_state) {
    // While editing a lighting slot, lock_led_task owns the Caps Lock LED.
    if (!led_update_user(led_state) || rgb_record_is_editing()) {
        return false;
    }
    led_update_ports(led_state);
    return true;
}

/* Side light presets */

static const struct {
    uint8_t mode;
    uint8_t hue;
    uint8_t sat;
} side_presets[] = {
    {RGBLIGHT_MODE_RAINBOW_SWIRL + 5, 0, 0}, {RGBLIGHT_MODE_RAINBOW_MOOD + 2, 0, 0}, {RGBLIGHT_MODE_BREATHING, 0, 0}, {RGBLIGHT_MODE_STATIC_LIGHT, 0, 255}, {RGBLIGHT_MODE_STATIC_LIGHT, 40, 255}, {RGBLIGHT_MODE_STATIC_LIGHT, 80, 255}, {RGBLIGHT_MODE_STATIC_LIGHT, 120, 255}, {RGBLIGHT_MODE_STATIC_LIGHT, 160, 255}, {RGBLIGHT_MODE_STATIC_LIGHT, 200, 255}, {RGBLIGHT_MODE_STATIC_LIGHT, 0, 0},
};

// Cycle through the stock firmware's side light presets, then off.
static void side_light_next_preset(void) {
    uint8_t count   = ARRAY_SIZE(side_presets);
    uint8_t current = count; // off

    if (rgblight_is_enabled()) {
        current = count + 1; // unknown
        for (uint8_t i = 0; i < count; i++) {
            if (side_presets[i].mode == rgblight_get_mode() && (side_presets[i].mode != RGBLIGHT_MODE_STATIC_LIGHT || (side_presets[i].hue == rgblight_get_hue() && side_presets[i].sat == rgblight_get_sat()))) {
                current = i;
                break;
            }
        }
    }

    uint8_t next = current + 1 > count ? 0 : current + 1;
    if (next == count) {
        rgblight_disable();
        return;
    }

    rgblight_enable();
    rgblight_mode(side_presets[next].mode);
    if (side_presets[next].mode == RGBLIGHT_MODE_STATIC_LIGHT) {
        rgblight_sethsv(side_presets[next].hue, side_presets[next].sat, rgblight_get_val());
    }
    rgblight_set_speed(next == 0 ? 255 : 200);
}

/* Key handling */

static deferred_token reset_token = INVALID_DEFERRED_TOKEN;

static uint32_t reset_reboot(uint32_t trigger_time, void *cb_arg) {
    eeconfig_disable();
    soft_reset_keyboard();
    return 0;
}

static uint32_t reset_settings(uint32_t trigger_time, void *cb_arg) {
    reset_token = INVALID_DEFERRED_TOKEN;
    blink_all((rgb_t){0x10, 0x10, 0x10}, 3);
    defer_exec(1500, reset_reboot, NULL);
    return 0;
}

// Paint physical positions before combos replace them with a synthetic
// event. Only consume releases for presses the editor took, even if editing
// starts or stops while a key is held.
static bool         layer_key_used;
static matrix_row_t painted[MATRIX_ROWS];

bool pre_process_record_kb(uint16_t keycode, keyrecord_t *record) {
    if (!pre_process_record_user(keycode, record)) return false;

    keyevent_t event = record->event;
    uint8_t    row   = event.key.row;
    uint8_t    col   = event.key.col;
    if (!IS_KEYEVENT(event) || row >= MATRIX_ROWS || col >= MATRIX_COLS) return !rgb_record_is_editing();

    matrix_row_t bit         = (matrix_row_t)1 << col;
    bool         was_painted = painted[row] & bit;
    painted[row] &= ~bit;
    if (!event.pressed && was_painted) return false;
    if (!rgb_record_is_editing()) return true;

    if (IS_QK_MOMENTARY(keycode)) {
        // Fn on its own colours the Fn key.
        if (event.pressed) {
            layer_key_used = false;
        } else if (!layer_key_used) {
            rgb_record_cycle_key(row, col);
        }
        return true;
    }

    if (!event.pressed) return true;
    layer_key_used = true;
    switch (keycode) {
        case REC_SL1:
        case REC_SL2:
        case REC_SL3:
        case REC_TOG:
        case RM_NEXT:
            return true;
    }

    painted[row] |= bit;
    rgb_record_cycle_key(row, col);
    return false;
}

bool process_record_kb(uint16_t keycode, keyrecord_t *record) {
    if (!process_record_user(keycode, record)) {
        return false;
    }

    switch (keycode) {
        case BT_PRF1:
        case BT_PRF2:
        case BT_PRF3:
            process_device_key(CONNECTION_HOST_BLUETOOTH, keycode - BT_PRF1, record);
            return false;
        case P2P4G:
            process_device_key(CONNECTION_HOST_2P4GHZ, -1, record);
            return false;
        case BAT_LVL:
            show_battery_level = record->event.pressed && linker_is_active();
            return false;
        case SL_NEXT:
            if (record->event.pressed) {
                side_light_next_preset();
            }
            return false;
        case REC_SL1:
        case REC_SL2:
        case REC_SL3:
            if (record->event.pressed) {
                kb_config.record_slot = keycode - REC_SL1;
                kb_config_save();
                rgb_record_show(kb_config.record_slot);
                led_update_ports(host_keyboard_led_state());
            }
            return false;
        case REC_TOG:
            if (record->event.pressed) {
                rgb_record_toggle_edit();
                layer_key_used = true; // the Fn key used for this doesn't get coloured
                if (!rgb_record_is_editing()) {
                    led_update_ports(host_keyboard_led_state());
                }
            }
            return false;
        case RM_NEXT:
            if (record->event.pressed && rgb_record_is_editing()) {
                rgb_record_stop_edit();
                led_update_ports(host_keyboard_led_state());
            }
            return true;
        case EE_CLR:
            // Hold to reset all settings.
            cancel_deferred_exec(reset_token);
            reset_token = record->event.pressed ? defer_exec(RESET_HOLD_TIME, reset_settings, NULL) : INVALID_DEFERRED_TOKEN;
            return false;
        case NK_TOGG:
            if (record->event.pressed) {
                // Green when turning NKRO on, red when turning it off.
                blink_all(keymap_config.nkro ? (rgb_t){0x6E, 0x00, 0x00} : (rgb_t){0x00, 0x6E, 0x00}, 1);
            }
            return true;
        case RM_SPDU:
            if (record->event.pressed && rgb_matrix_get_speed() >= 255) {
                blink_limit();
            }
            return true;
        case RM_SPDD:
            if (record->event.pressed && rgb_matrix_get_speed() <= RGB_MATRIX_SPD_STEP) {
                blink_limit();
                return false; // don't stop the animation
            }
            return true;
        case RM_VALU:
            if (record->event.pressed && rgb_matrix_get_val() >= RGB_MATRIX_MAXIMUM_BRIGHTNESS - RGB_MATRIX_VAL_STEP) {
                blink_limit();
            }
            return true;
        case RM_VALD:
            if (record->event.pressed && rgb_matrix_get_val() <= RGB_MATRIX_VAL_STEP) {
                blink_limit();
            }
            return true;
        case KC_LGUI:
        case KC_RGUI:
            // The Win key lock doesn't apply to the macOS layers.
            if (is_mac() && keymap_config.no_gui) {
                if (record->event.pressed) {
                    register_code(keycode);
                } else {
                    unregister_code(keycode);
                }
                return false;
            }
            return true;
    }

    return true;
}

layer_state_t default_layer_state_set_kb(layer_state_t state) {
    if (wireless_started) {
        bool mac = get_highest_layer(state) == MAC_BASE_LAYER;

        blink_cancel(mac ? LED_OS_WIN : LED_OS_MAC, mac ? LED_OS_WIN : LED_OS_MAC);
        blink(mac ? LED_OS_MAC : LED_OS_WIN, mac ? LED_OS_MAC : LED_OS_WIN, (rgb_t){0xFF, 0xFF, 0xFF}, 250, 3);
    }
    return default_layer_state_set_user(state);
}

/* RGB */

bool rgb_matrix_indicators_advanced_kb(uint8_t led_min, uint8_t led_max) {
    // The side light bar isn't part of the matrix effects, so always paint it.
    side_light_render();

    if (!rgb_matrix_indicators_advanced_user(led_min, led_max)) {
        return false;
    }

    connection_indicator_render();
    if (!rgb_record_is_editing()) {
        battery_indicator_render();
    }
    blink_render();
    battery_level_render();

    return true;
}

/* Power management */

#define LED_POWER_OFF_DELAY 1000 // longer than any indicator's dark phase (reconnecting blinks every 500 ms)

// The WS2812 driver's frame buffer, which ws2812.h doesn't declare.
extern ws2812_led_t ws2812_leds[WS2812_LED_COUNT];

// The LEDs draw power even when they're dark, so switch them off while every one of them is: backlight off, no
// indicators, side light off. A short delay keeps the power on through dark moments in an effect.
static void led_power_task(void) {
    static bool     dark_before = false;
    static uint32_t dark_since  = 0;

    if (suspended) {
        dark_before = false; // suspend_power_down_kb() switched it off, and suspend_wakeup_init_kb() switches it on
        return;
    }
    bool dark = true;
    for (uint8_t i = 0; i < WS2812_LED_COUNT && dark; i++) {
        dark = !(ws2812_leds[i].r | ws2812_leds[i].g | ws2812_leds[i].b);
    }
    if (!dark) {
        // The frame that lit up went to unpowered LEDs; the next one, a few milliseconds later, shows.
        dark_before = false;
        gpio_write_pin_high(LED_POWER_EN_PIN);
    } else if (!dark_before) {
        dark_before = true;
        dark_since  = timer_read32();
    } else if (timer_elapsed32(dark_since) >= LED_POWER_OFF_DELAY) {
        gpio_write_pin_low(LED_POWER_EN_PIN);
    }
}

void suspend_power_down_kb(void) {
    suspended = true;
    gpio_write_pin_low(LED_POWER_EN_PIN);
    gpio_write_pin_low(WIN_LOCK_LED_PIN);
    suspend_power_down_user();
}

void suspend_wakeup_init_kb(void) {
    suspended = false;
    gpio_write_pin_high(LED_POWER_EN_PIN);
    if (wireless_started) {
        // Reconnect to the current device.
        linker_reconnect();
    }
    suspend_wakeup_init_user();
}

/* Low power */

void low_power_enter_kb(low_power_level_t level) {
    if (level >= LOW_POWER_STOP) {
        // Sleeping already switched the LED power off.
        gpio_write_pin_low(LED_BOOST_EN_PIN);
        gpio_write_pin_low(LED_CAPS_LOCK_PIN);
        gpio_write_pin_low(WIN_LOCK_LED_PIN);
    }
    low_power_enter_user(level);
}

void low_power_exit_kb(low_power_level_t level, low_power_wake_t reason) {
    if (level >= LOW_POWER_STOP) {
        gpio_write_pin(LED_BOOST_EN_PIN, !gpio_read_pin(CHARGER_CABLE_PIN));
        // The enter hook switched the Caps Lock LED off; led_task only acts on changes.
        led_set(host_keyboard_leds());
    }
    if (level == LOW_POWER_OFF) {
        battery_empty = false;
    }
    low_power_exit_user(level, reason);
}

/* Battery: the module measures it */

void battery_driver_init(void) {}

uint8_t battery_driver_sample_percent(void) {
    return *md_getp_bat();
}

/* Init and tasks */

void keyboard_pre_init_kb(void) {
    gpio_set_pin_output(LED_POWER_EN_PIN);
    gpio_write_pin_high(LED_POWER_EN_PIN);
    gpio_set_pin_output(LED_BOOST_EN_PIN);
    gpio_write_pin_high(LED_BOOST_EN_PIN);
    gpio_set_pin_output(WIN_LOCK_LED_PIN);
    gpio_write_pin_low(WIN_LOCK_LED_PIN);

    gpio_set_pin_input(CHARGER_CABLE_PIN);
    gpio_set_pin_input_high(CHARGER_FULL_PIN);
    gpio_set_pin_input_high(MODE_SWITCH_BT_PIN);
    gpio_set_pin_input_high(MODE_SWITCH_2G4_PIN);

    keyboard_pre_init_user();
}

void keyboard_post_init_kb(void) {
    eeconfig_read_kb_datablock(&kb_config, KB_CONFIG_OFFSET, sizeof(kb_config));
    rgb_record_init(kb_config.record_slot);

    // A brightness saved before the maximum was lowered only gets clamped when it changes; clamp it now. Directly:
    // rgb_matrix_sethsv() does nothing while the lighting is off.
    if (rgb_matrix_config.hsv.v > RGB_MATRIX_MAXIMUM_BRIGHTNESS) {
        rgb_matrix_config.hsv.v = RGB_MATRIX_MAXIMUM_BRIGHTNESS;
        eeconfig_force_flush_rgb_matrix();
    }

    linker_init(kb_config.bt_profile);
    // Pick the host before the first host_task(); the module is told once it has booted.
    connection_set_host_noeeprom(mode_switch_host(mode_switch_read()));
    defer_exec(100, wireless_boot, NULL);

    // The mode switch wakes the keyboard; when it's off because the battery is empty, only plugging in the cable does.
    low_power_wake_pin(MODE_SWITCH_BT_PIN, LOW_POWER_EDGE_BOTH, 0);
    low_power_wake_pin(MODE_SWITCH_2G4_PIN, LOW_POWER_EDGE_BOTH, 0);
    low_power_wake_pin(CHARGER_CABLE_PIN, LOW_POWER_EDGE_RISING, LOW_POWER_WAKE_OFF);

    keyboard_post_init_user();
}

void housekeeping_task_kb(void) {
    // Once the slot disappears, key presses must go back to typing.
    if (rgb_record_is_editing() && !rgb_record_slot_visible()) {
        rgb_record_stop_edit();
        led_update_ports(host_keyboard_led_state());
    }
    linker_task();
    if (wireless_started) {
        mode_switch_task();
    }
    charger_task();
    battery_shutdown_task();
    reconnect_timeout_task();
    lock_led_task();
    led_power_task();

    housekeeping_task_user();
}

#ifdef PQP_ENABLE
bool pqp_switch_128_1(bool set, bool value) {
    if (set) show_battery_level = value;
    return show_battery_level;
}
#endif

#ifdef PQP_POWER_ENABLE
#    include "pqp/power.h"

uint8_t pqp_charge_state(void) {
    return !cable_connected ? PQP_CHARGE_DISCONNECTED : battery_full ? PQP_CHARGE_FULL : PQP_CHARGE_CHARGING;
}

bool pqp_host_allowed_kb(connection_host_t host, bool pair) {
    return mode_switch_allows(host);
}

void pqp_host_selected_kb(connection_host_t host, bool pair) {
    disconnected_since = 0;
    if (pair) connection_unpair(host);
}
#endif
