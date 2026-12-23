// Copyright 2025 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

#include "raw_hid.h"
#include "host.h"
#ifdef PQP_ENABLE
#    include "pqp/pqp.h"
#endif
#ifdef RAW_HID_BOOTLOADER_ENABLE
#    include "quantum.h"
#    include "timer.h"
#    ifdef LOW_POWER_ENABLE
#        include "low_power.h"
#    endif
#endif
#ifdef SUPERLUMI_ENABLE
#    include "superlumi.h"
#endif

void raw_hid_send(uint8_t *data, uint8_t length) {
    host_raw_hid_send(data, length);
}

#ifdef RAW_HID_BOOTLOADER_ENABLE
static bool     bootloader_requested;
static uint32_t bootloader_requested_at;

void raw_hid_bootloader_task(void) {
    // As QK_BOOT does: released keys, stopped sounds and the keyboard's own shutdown first
    if (bootloader_requested && timer_elapsed32(bootloader_requested_at) >= RAW_HID_BOOTLOADER_DELAY) reset_keyboard();
}
#endif

void raw_hid_receive_from(host_driver_t *from, uint8_t *data, uint8_t length) {
#ifdef PQP_ENABLE
    if (length && data[0] == 0xF1) {
        if (from && from == host_get_active_driver()) pqp_receive(data, length);
        return;
    }
#endif
#ifdef RAW_HID_BOOTLOADER_ENABLE
    // A development option: any program on the computer can restart the keyboard in its bootloader, and flash it.
    // Answered first, as it came, so the program knows; the restart comes from raw_hid_bootloader_task(), so the
    // answer gets out first, also through a wireless receiver whose driver sends from its own task
    if (length > 0 && data[0] == RAW_HID_BOOTLOADER_ID) {
        // The answer goes to the active connection, so only it may ask: not, say, a program on a second computer
        // through the dongle while the keyboard is switched to USB
        if (from != host_get_active_driver()) return;
        raw_hid_send(data, length);
        bootloader_requested    = true;
        bootloader_requested_at = timer_read32();
#    ifdef LOW_POWER_ENABLE
        // Awake until then: a request that only woke the MCU for a moment mustn't let it stop again first
        low_power_wakeup();
        low_power_inhibit(); // for good: it restarts
#    endif
        return;
    }
#endif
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
#if defined(SUPERLUMI_ENABLE) && !defined(PQP_ENABLE)
    if (superlumi_raw_hid_receive(data, length)) {
        raw_hid_send(data, length);
    }
#endif
}
