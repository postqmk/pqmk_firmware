// Copyright 2024 QMK
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

// Raw HID (VIA) over the 2.4 GHz dongle; the module doesn't offer it over Bluetooth. Sending goes through the host driver:
// QMK core routes raw_hid_send() to the active host's driver, so the USB
// driver handles wired mode and linker_send_raw_hid() handles wireless.

#ifdef RAW_ENABLE

#    include "quantum.h"
#    include "raw_hid.h"
#    include "usb_descriptor.h"
#    include "linker.h"
#    include "connection.h"

void linker_send_raw_hid(uint8_t *data, uint8_t length) {
    if (length != RAW_EPSIZE) {
        return;
    }

    md_send_raw(data, length);
}

void md_receive_raw_cb(uint8_t *data, uint8_t length) {
    raw_hid_receive_from(connection_get_host_driver(CONNECTION_HOST_2P4GHZ), data, length);
}

#endif
