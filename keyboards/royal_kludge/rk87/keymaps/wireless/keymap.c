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

static bool pairing_held;
static uint16_t pairing_start;
static connection_host_t pairing_host;
static uint8_t pairing_profile;

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    // ISP needs a live USB host. Ignore the chord on battery or while typing over the radio.
    if (keycode == QK_BOOT) {
        return connection_get_host() == CONNECTION_HOST_USB && sh68f90_usb_active() && usb_device_state_get_configure_state() == USB_DEVICE_STATE_CONFIGURED;
    }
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
