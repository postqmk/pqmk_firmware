// Copyright 2025 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

#include "raw_hid.h"
#include "host.h"
#ifdef SUPERLUMI_ENABLE
#    include "superlumi.h"
#endif

void raw_hid_send(uint8_t *data, uint8_t length) {
    host_raw_hid_send(data, length);
}

void raw_hid_receive_from(host_driver_t *from, uint8_t *data, uint8_t length) {
#ifdef SUPERLUMI_ENABLE
    // Replies only go to the active connection, so SuperLumi only takes commands from it: not, say, from a program on
    // a second computer through the dongle while the keyboard is switched to USB
    if (length > 0 && data[0] == SUPERLUMI_RAW_HID_ID && from != host_get_active_driver()) return;
#endif
    raw_hid_receive(data, length);
}

__attribute__((weak)) void raw_hid_receive(uint8_t *data, uint8_t length) {
    // Users should #include "raw_hid.h" in their own code
    // and implement this function there. Leave this as weak linkage
    // so users can opt to not handle data coming in.
#ifdef SUPERLUMI_ENABLE
    if (superlumi_raw_hid_receive(data, length)) {
        raw_hid_send(data, length);
    }
#endif
}
