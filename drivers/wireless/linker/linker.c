// Copyright 2024 Su (@isuua)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#include "quantum.h"
#include "linker.h"
#include "linker_smsg.h"
#ifdef LOW_POWER_ENABLE
#    include "low_power.h"
#    include "uart.h"
#endif

// How long an NKRO report waits for the module to take what's queued before it, in milliseconds.
#ifndef LINKER_FLUSH_TIME
#    define LINKER_FLUSH_TIME 20
#endif

static uint8_t wls_devs      = DEVS_USB; // the device the module is switched to
static uint8_t bt_profile    = 0;
static bool    started       = false;
static bool    pairing       = false;
static bool    pending       = false; // a switch for linker_task() to send
static bool    pending_reset = false;

void last_matrix_activity_trigger(void);

/*
 * Switch the module to a device. `reset` clears the pairing on that slot and starts
 * pairing. The command is sent from linker_task(), so a host change (the old host's
 * disconnect, then the new host's connect) only sends the final device.
 */
static void linker_switch(uint8_t devs, bool reset) {
    if (wls_devs != devs || reset) {
        *md_getp_state()     = MD_STATE_DISCONNECTED;
        *md_getp_indicator() = 0;
    }
    // A reset still applies if the same device is switched to again before it's sent.
    pending_reset = reset || (pending && pending_reset && wls_devs == devs);
    wls_devs      = devs;
    pairing       = pending_reset;
    pending       = true;
}

void linker_reconnect(void) {
    linker_switch(wls_devs, false);
}

bool linker_is_active(void) {
    return wls_devs != DEVS_USB;
}

static connection_host_t linker_host(void) {
    return wls_devs == DEVS_2G4 ? CONNECTION_HOST_2P4GHZ : linker_is_active() ? CONNECTION_HOST_BLUETOOTH : CONNECTION_HOST_NONE;
}

// The module reports the computer of the device it's connected to suspending or resuming.
void linker_receive_host_state(bool resume) {
    connection_host_t host = linker_host();
    if (host != CONNECTION_HOST_NONE) {
        connection_host_suspended(host, !resume);
    }
}

// Messages are still queued for the module.
static bool linker_busy(void) {
    return smsg_is_busy();
}

bool linker_is_pairing(void) {
    if (*md_getp_state() == MD_STATE_CONNECTED) {
        pairing = false;
    }
    return linker_is_active() && (pairing || *md_getp_state() == MD_STATE_PAIRING);
}

static connection_link_state_t linker_link_state(void) {
    if (!linker_is_active()) return CONNECTION_LINK_UNKNOWN;
    if (linker_is_pairing()) return CONNECTION_LINK_PAIRING;
    return *md_getp_state() == MD_STATE_CONNECTED ? CONNECTION_LINK_CONNECTED : CONNECTION_LINK_SEARCHING;
}

static bool linker_ready_to_send(void) {
    if (*md_getp_state() == MD_STATE_PAIRING) {
        return false;
    }

    if (*md_getp_state() != MD_STATE_CONNECTED) {
        linker_reconnect();
        return false;
    }

    return true;
}

static uint8_t linker_keyboard_leds(void) {
    if (*md_getp_state() == MD_STATE_CONNECTED) {
        return *md_getp_indicator();
    }

    return 0;
}

#ifdef NKRO_BOOT_COMPAT_ENABLE
// The combined USB report includes all held keys in its bitmap. Use that
// view so the module keeps its own stable boot and overflow assignments.
typedef report_keyboard_nkro_t linker_nkro_report_t;
#else
typedef report_nkro_t linker_nkro_report_t;

static void linker_send_keyboard(report_keyboard_t *report) {
    uint8_t wls_report_kb[MD_SND_CMD_KB_LEN] = {0};

    if (!linker_ready_to_send()) {
        return;
    }

    if (report != NULL) {
        memcpy(wls_report_kb, (uint8_t *)report, sizeof(wls_report_kb));
    }
    md_send_kb(wls_report_kb);
}
#endif

static bool nkro_has_key(const linker_nkro_report_t *report, uint8_t usageid) {
    return (usageid >> 3) < NKRO_REPORT_BITS && (report->bits[usageid >> 3] & (1 << (usageid & 7)));
}

/*
 * The module has no protocol flag, so NKRO is emulated: the first six keys are sent in a boot keyboard report and only
 * the overflow goes into the NKRO report. A key stays in the report it went into for as long as it's held: hosts like
 * Linux apply each report's changes on their own, so a key moving from one report to the other would look released.
 */
static void linker_send_nkro(linker_nkro_report_t *report) {
    static report_keyboard_t temp_report_keyboard                 = {0};
    static uint8_t           wls_report_nkro[MD_SND_CMD_NKRO_LEN] = {0};

    if (!linker_ready_to_send()) {
        return;
    }

    if (report != NULL) {
        temp_report_keyboard.mods = report->mods;

        // Drop released keys from both reports; held ones stay where they are, gaps and all
        for (uint8_t i = 0; i < KEYBOARD_REPORT_KEYS; i++) {
            if (temp_report_keyboard.keys[i] && !nkro_has_key(report, temp_report_keyboard.keys[i])) {
                temp_report_keyboard.keys[i] = 0x00;
            }
        }
        for (uint8_t usageid = 0; usageid < MD_SND_CMD_NKRO_LEN * 8; usageid++) {
            if (!nkro_has_key(report, usageid)) {
                wls_report_nkro[usageid / 8] &= ~(1 << (usageid % 8));
            }
        }

        // Every newly held key goes into a free boot report slot, or the NKRO report when there is none
        for (uint16_t usageid = 0; usageid < NKRO_REPORT_BITS * 8; usageid++) {
            if (!nkro_has_key(report, usageid) || (usageid < MD_SND_CMD_NKRO_LEN * 8 && (wls_report_nkro[usageid / 8] & (1 << (usageid % 8))))) {
                continue;
            }
            uint8_t free = KEYBOARD_REPORT_KEYS;
            bool    in   = false;
            for (uint8_t i = 0; i < KEYBOARD_REPORT_KEYS; i++) {
                if (temp_report_keyboard.keys[i] == usageid) {
                    in = true;
                    break;
                }
                if (!temp_report_keyboard.keys[i] && free == KEYBOARD_REPORT_KEYS) {
                    free = i;
                }
            }
            if (in) {
                continue;
            }
            if (free < KEYBOARD_REPORT_KEYS) {
                temp_report_keyboard.keys[free] = usageid;
            } else if (usageid < MD_SND_CMD_NKRO_LEN * 8) {
                wls_report_nkro[usageid / 8] |= 1 << (usageid % 8);
            }
        }
    } else {
        memset(&temp_report_keyboard, 0, sizeof(temp_report_keyboard));
        memset(wls_report_nkro, 0, sizeof(wls_report_nkro));
    }

    // Let the module take what's queued first: a macro sends its reports faster than the queue empties, and one
    // that doesn't fit is lost. Not for long: nothing else runs meanwhile, and a module that doesn't answer mustn't
    // hold the keyboard up.
    for (uint32_t start = timer_read32(); smsg_is_busy() && timer_elapsed32(start) < LINKER_FLUSH_TIME;) {
        md_main_task();
    }
    // The module may have disconnected meanwhile: the boot report and the NKRO report go together or not at all.
    if (linker_ready_to_send()) {
        md_send_kb((uint8_t *)&temp_report_keyboard);
        md_send_nkro(wls_report_nkro);
    }
}

static void linker_send_mouse(report_mouse_t *report) {
    typedef struct {
        uint8_t buttons;
        int8_t  x;
        int8_t  y;
        int8_t  z;
        int8_t  h;
    } PACKED wls_report_mouse_t;

    wls_report_mouse_t wls_report_mouse = {0};

    if (!linker_ready_to_send()) {
        return;
    }

    if (report != NULL) {
        wls_report_mouse.buttons = report->buttons;
        wls_report_mouse.x       = report->x;
        wls_report_mouse.y       = report->y;
        wls_report_mouse.z       = report->h;
        wls_report_mouse.h       = report->v;
    }

    md_send_mouse((uint8_t *)&wls_report_mouse);
}

static void linker_send_extra(report_extra_t *report) {
    if (!linker_ready_to_send() || report == NULL) {
        return;
    }

    uint16_t usage = report->usage;

    if (report->report_id == REPORT_ID_SYSTEM) {
        // One bit per key the module knows, and none for a release.
        uint8_t keys = usage >= SYSTEM_POWER_DOWN && usage <= SYSTEM_WAKE_UP ? 1 << (usage - SYSTEM_POWER_DOWN) : 0;
        md_send_system(&keys);
    } else {
        md_send_consumer((uint8_t *)&usage);
    }
}

// The module is connected to one device at a time: only the host it's switched to can be the connected one.
static bool bt_is_connected(void) {
    return linker_host() == CONNECTION_HOST_BLUETOOTH && *md_getp_state() == MD_STATE_CONNECTED;
}

static bool p2g4_is_connected(void) {
    return linker_host() == CONNECTION_HOST_2P4GHZ && *md_getp_state() == MD_STATE_CONNECTED;
}

// The module takes NKRO reports regardless of the USB protocol.
static bool linker_can_send_nkro(void) {
    return true;
}

/* Bluetooth: one profile per device the module remembers. */

static void bt_connect(void) {
    linker_switch(DEVS_BT1 + bt_profile, false);
}

// Idle the module, unless the next host is wireless too and switches it again.
static void linker_disconnect(void) {
    linker_switch(DEVS_USB, false);
}

static uint8_t bt_get_profile(void) {
    return bt_profile;
}

void linker_restore_bt_profile(uint8_t profile) {
    bt_profile = profile < LINKER_BT_PROFILES ? profile : 0;
    if (wls_devs >= DEVS_BT1 && wls_devs <= DEVS_BT5) {
        bt_connect();
    }
}

static void bt_set_profile(uint8_t profile) {
    if (profile == bt_profile) {
        return;
    }
    linker_restore_bt_profile(profile);
    linker_bt_profile_changed_kb(bt_profile);
}

// Pairing switches the module to the device, so only the host it's on can be paired anew: unpairing the other one
// would take the module away from under the connection.
static void bt_unpair(void) {
    if (linker_host() == CONNECTION_HOST_BLUETOOTH) {
        linker_switch(DEVS_BT1 + bt_profile, true);
    }
}

/* 2.4 GHz dongle */

static void p2g4_connect(void) {
    linker_switch(DEVS_2G4, false);
}

static void p2g4_unpair(void) {
    if (linker_host() == CONNECTION_HOST_2P4GHZ) {
        linker_switch(DEVS_2G4, true);
    }
}

// Both hosts send through the module, which knows which device it's switched to.
static host_driver_t bt_driver = {
    .keyboard_leds = linker_keyboard_leds,
#ifdef NKRO_BOOT_COMPAT_ENABLE
    .send_keyboard_nkro = linker_send_nkro,
#else
    .send_keyboard = linker_send_keyboard,
    .send_nkro     = linker_send_nkro,
#endif
    .send_mouse    = linker_send_mouse,
    .send_extra    = linker_send_extra,
    // No raw HID: the module's Bluetooth HID descriptor has no raw interface.
    .is_connected  = bt_is_connected,
    .can_send_nkro = linker_can_send_nkro,
    .connect       = bt_connect,
    .disconnect    = linker_disconnect,
    .profile_count = LINKER_BT_PROFILES,
    .get_profile   = bt_get_profile,
    .set_profile   = bt_set_profile,
    .unpair        = bt_unpair,
    .link_state    = linker_link_state,
    .busy          = linker_busy,
};

static host_driver_t p2g4_driver = {
    .keyboard_leds = linker_keyboard_leds,
#ifdef NKRO_BOOT_COMPAT_ENABLE
    .send_keyboard_nkro = linker_send_nkro,
#else
    .send_keyboard = linker_send_keyboard,
    .send_nkro     = linker_send_nkro,
#endif
    .send_mouse    = linker_send_mouse,
    .send_extra    = linker_send_extra,
#ifdef RAW_ENABLE
    .send_raw_hid = linker_send_raw_hid,
#endif
    .is_connected  = p2g4_is_connected,
    .can_send_nkro = linker_can_send_nkro,
    .connect       = p2g4_connect,
    .disconnect    = linker_disconnect,
    .unpair        = p2g4_unpair,
    .link_state    = linker_link_state,
    .busy          = linker_busy,
};

__attribute__((weak)) void linker_bt_profile_changed_kb(uint8_t profile) {}

void linker_init(uint8_t profile) {
    linker_restore_bt_profile(profile);
    md_init();
    connection_register_host(CONNECTION_HOST_BLUETOOTH, &bt_driver);
    connection_register_host(CONNECTION_HOST_2P4GHZ, &p2g4_driver);
#ifdef LOW_POWER_ENABLE
    // The module talking wakes the MCU from stop, for linker_task() to read; it doesn't wake the keyboard by itself.
    low_power_wake_pin(UART_RX_PIN, LOW_POWER_EDGE_FALLING, LOW_POWER_WAKE_CHECK);
#endif
}

void linker_start(void) {
    started = true;
    linker_reconnect();
}

void linker_task(void) {
    md_main_task();

    if (started && pending) {
        pending = false;
        last_matrix_activity_trigger();
        md_devs_change(wls_devs, pending_reset);
    }
}
