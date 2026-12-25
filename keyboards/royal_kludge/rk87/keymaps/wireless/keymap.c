// SPDX-License-Identifier: GPL-2.0-or-later
#include QMK_KEYBOARD_H
#include "connection.h"
#include "sh68f90/power.h"
#include "usb_device_state.h"

#ifdef BK3632_DONGLE_ONLY
enum radio_keys { RADIO_PAIR = QK_USER };
#    define RADIO_BT1 KC_TRNS
#    define RADIO_BT2 KC_TRNS
#    define RADIO_BT3 KC_TRNS
#else
enum radio_keys { RADIO_BT1 = QK_USER, RADIO_BT2, RADIO_BT3, RADIO_PAIR };
#endif

#ifdef RK87_PWM
#    include "rk87_pwm.h"
#    include "battery_driver.h"
// Leave the retired rainbow preset unused so saved PQP bindings keep their IDs.
enum lighting_keys { LIGHT_GREEN = RADIO_PAIR + 1, LIGHT_RED, LIGHT_BLUE, LIGHT_HELD, SHOW_BATTERY = LIGHT_HELD + 2 };
#endif

#include "../layout.h"

#ifndef BK3632_DONGLE_ONLY
// The keymap's eeconfig word mirrors the radio channels. Zero is the
// dongle, 1..3 are Bluetooth. USB is always a temporary override.
void rk87_wireless_on_user(void) {
    uint32_t channel = eeconfig_read_user();
#    ifdef RK87_RADIO_SWITCH
    if (channel < 1 || channel > 3) channel = 1;
#    endif
    if (channel >= 1 && channel <= 3) {
        connection_set_profile(CONNECTION_HOST_BLUETOOTH, channel - 1);
        connection_set_host_noeeprom(CONNECTION_HOST_BLUETOOTH);
    } else {
        connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    }
}
#endif

#ifdef RK87_PWM
#    ifdef DYNAMIC_MACRO_ASYNC
static uint8_t recording_row;

bool dynamic_macro_record_start_user(int8_t direction) {
    recording_row = direction > 0 ? 1 : 2;
    return true;
}

bool dynamic_macro_record_end_user(int8_t direction) {
    recording_row = 0;
    return true;
}
#    else
#        define recording_row 0
#    endif

static uint8_t device_key(void) {
    switch (connection_get_host()) {
        case CONNECTION_HOST_BLUETOOTH:
            return 1 + connection_get_profile(CONNECTION_HOST_BLUETOOTH);
        case CONNECTION_HOST_2P4GHZ:
            return 4;
        default:
            return 0;
    }
}

bool rgb_matrix_indicators_user(void) {
    // Q/W/E select Bluetooth profiles and R selects the dongle.
    uint8_t key      = device_key();
    bool    blinking = connection_indicator_render(key ? g_led_config.matrix_co[key][2] : NO_LED);
    if (rk87_battery_held) {
        // Replace the complete effect, including the link blink, until release.
        uint8_t percent = battery_driver_sample_percent();
        rgb_matrix_set_color_all(0, 0, 0);
        if (percent == BATTERY_PERCENT_UNKNOWN) {
            rgb_matrix_set_color(g_led_config.matrix_co[5][4], 0, 0, 128); // B, unavailable
        } else if (!percent) {
            rgb_matrix_set_color(g_led_config.matrix_co[5][4], 128, 0, 0);
        } else {
            // 1 through 0 are consecutive drives, all on sense column 1.
            bool low = percent <= RK87_LOW_BATTERY_PERCENT;
            for (uint8_t row = 1; row * 10 <= percent; ++row)
                rgb_matrix_set_color(g_led_config.matrix_co[row][1], low ? 128 : 0, low ? 0 : 128, 0);
        }
        return true;
    }
    rk87_pwm_set_indicator_active(blinking || recording_row != 0);
    if (recording_row) {
        // Z or X stays red even at zero RGB brightness.
        rgb_matrix_set_color(g_led_config.matrix_co[recording_row][4], 255, 0, 0);
    }
    return true;
}
#endif

static bool pairing_held;
static uint16_t pairing_start;
static connection_host_t pairing_host;
static uint8_t pairing_profile;

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    // ISP needs a live USB host. Ignore the chord on battery or while typing over the radio.
    if (keycode == QK_BOOT) {
        return connection_get_host() == CONNECTION_HOST_USB && sh68f90_usb_active() && usb_device_state_get_configure_state() == USB_DEVICE_STATE_CONFIGURED;
    }
#ifdef RK87_PWM
    if (keycode == SHOW_BATTERY) {
        rk87_battery_held = record->event.pressed;
        return false;
    }
    if (keycode >= LIGHT_GREEN && keycode <= LIGHT_HELD) {
        if (record->event.pressed) {
            rgb_matrix_enable();
            uint8_t hue = keycode == LIGHT_RED ? 0 : keycode == LIGHT_BLUE ? 170 : 85;
            rgb_matrix_sethsv(hue, 255, rgb_matrix_get_val());
            rgb_matrix_mode(keycode == LIGHT_HELD ? RGB_MATRIX_HELD_KEYS : RGB_MATRIX_SOLID_COLOR);
        }
        return false;
    }
#endif
#ifndef BK3632_DONGLE_ONLY
    if (keycode >= RADIO_BT1 && keycode <= RADIO_BT3) {
        if (record->event.pressed) {
            uint8_t slot = keycode - RADIO_BT1;
            connection_set_profile(CONNECTION_HOST_BLUETOOTH, slot);
            connection_set_host_noeeprom(CONNECTION_HOST_BLUETOOTH);
            eeconfig_update_user(slot + 1);
        }
        return false;
    }
#endif
    if (keycode == OU_USB || keycode == OU_2P4G) {
        if (record->event.pressed) {
            connection_set_host_noeeprom(keycode == OU_USB ? CONNECTION_HOST_USB : CONNECTION_HOST_2P4GHZ);
#if !defined(BK3632_DONGLE_ONLY) && !defined(RK87_RADIO_SWITCH)
            if (keycode == OU_2P4G) eeconfig_update_user(0);
#endif
        }
        return false;
    }
    if (keycode == RADIO_PAIR) {
        pairing_held = record->event.pressed;
        if (pairing_held) {
            pairing_start = timer_read();
            pairing_host = connection_get_host();
            pairing_profile = connection_get_profile(pairing_host);
        }
        return false;
    }
    return true;
}

void housekeeping_task_user(void) {
    if (!pairing_held) return;
    if (pairing_host != connection_get_host() || pairing_profile != connection_get_profile(pairing_host)) {
        pairing_held = false;
    } else if (timer_elapsed(pairing_start) >= 3000) {
        pairing_held = false;
        connection_pair(connection_get_host());
    }
}
