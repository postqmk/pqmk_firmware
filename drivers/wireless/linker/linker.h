// Copyright 2024 Su (@isuua)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

// Driver for the Linker wireless module (Bluetooth and 2.4 GHz over UART).

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "connection.h"
#include "linker_module.h"
#include "linker_smsg.h"

// Bluetooth devices the module remembers, selected as profiles of the Bluetooth host (at most 5).
#ifndef LINKER_BT_PROFILES
#    define LINKER_BT_PROFILES 3
#endif

/**
 * Register the module's Bluetooth and 2.4 GHz connection hosts. Call before the
 * first host_task(), e.g. from keyboard_post_init_kb().
 *
 * \param bt_profile The Bluetooth profile to start with, e.g. restored from EEPROM.
 */
void linker_init(uint8_t bt_profile);

// Apply a stored preference without writing it back via the board callback.
void linker_restore_bt_profile(uint8_t profile);

/**
 * The module has booted: switch it to the active host. Until then, host changes
 * aren't passed on to the module.
 */
void linker_start(void);

// Talk to the module; call from the housekeeping task.
void linker_task(void);

// Ask the module to reconnect to the active host's device.
void linker_reconnect(void);

// Called by the module code when the module reports its computer suspending or resuming.
void linker_receive_host_state(bool resume);

// Whether a wireless host is the active host.
bool linker_is_active(void);

// Whether the module is pairing, or about to after an unpair.
bool linker_is_pairing(void);

// Called when the Bluetooth profile changes, e.g. to save it.
void linker_bt_profile_changed_kb(uint8_t profile);

#ifdef RAW_ENABLE
void linker_send_raw_hid(uint8_t *data, uint8_t length);
#endif
