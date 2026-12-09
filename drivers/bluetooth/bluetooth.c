// Copyright 2025 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

#include "bluetooth.h"

__attribute__((weak)) void bluetooth_init(void) {}

__attribute__((weak)) void bluetooth_task(void) {}

__attribute__((weak)) bool bluetooth_is_connected(void) {
    return true;
}

__attribute__((weak)) bool bluetooth_can_send_nkro(void) {
    return false;
}

__attribute__((weak)) uint8_t bluetooth_keyboard_leds(void) {
    return 0;
}

__attribute__((weak)) void bluetooth_send_keyboard(report_keyboard_t *report) {}

__attribute__((weak)) void bluetooth_send_nkro(report_nkro_t *report) {}

__attribute__((weak)) void bluetooth_send_mouse(report_mouse_t *report) {}

__attribute__((weak)) void bluetooth_send_consumer(uint16_t usage) {}

__attribute__((weak)) void bluetooth_send_system(uint16_t usage) {}

__attribute__((weak)) void bluetooth_send_raw_hid(uint8_t *data, uint8_t length) {}

static void bluetooth_send_extra(report_extra_t *report) {
    switch (report->report_id) {
        case REPORT_ID_SYSTEM:
            bluetooth_send_system(report->usage);
            return;
        case REPORT_ID_CONSUMER:
            bluetooth_send_consumer(report->usage);
            return;
    }
}

host_driver_t bluetooth_driver = {
    .keyboard_leds = bluetooth_keyboard_leds,
    .send_keyboard = bluetooth_send_keyboard,
    .send_nkro     = bluetooth_send_nkro,
    .send_mouse    = bluetooth_send_mouse,
    .send_extra    = bluetooth_send_extra,
#ifdef RAW_ENABLE
    .send_raw_hid = bluetooth_send_raw_hid,
#endif
    .is_connected  = bluetooth_is_connected,
    .can_send_nkro = bluetooth_can_send_nkro,
};
