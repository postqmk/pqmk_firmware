// Copyright 2025 QMK
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stdint.h>
#include <stdbool.h>

#include "compiler_support.h"
#include "eeconfig_types.h"
#include "host_driver.h"
#include "util.h"

/**
 * \enum connection_host_t
 *
 * An enumeration of the possible hosts.
 */
typedef enum connection_host_t {
    CONNECTION_HOST_AUTO,

    CONNECTION_HOST_NONE,
    CONNECTION_HOST_USB,
    CONNECTION_HOST_BLUETOOTH,
    CONNECTION_HOST_2P4GHZ,

    // Hosts without a predefined meaning, for keyboards to register: CONNECTION_HOST_CUSTOM + n.
    CONNECTION_HOST_CUSTOM = 0x10,
} connection_host_t;

#ifndef CONNECTION_MAX_HOSTS
// How many hosts keyboards can register with connection_register_host().
#    define CONNECTION_MAX_HOSTS 4
#endif

/**
 * \union connection_config_t
 *
 * Configuration structure for the connection subsystem.
 */
union connection_config_t {
    uint8_t           raw;
    connection_host_t desired_host : 8;
} PACKED;

STATIC_ASSERT(sizeof(connection_config_t) == sizeof(uint8_t), "Connection EECONFIG out of spec.");

/**
 * \brief Initialize the subsystem.
 *
 * This function must be called only once, before any of the below functions can be called.
 */
void connection_init(void);

/**
 * \brief Make a host available, sending its reports through the given driver.
 *
 * Keyboards call this from 'keyboard_pre_init_kb()' or 'keyboard_post_init_kb()'. USB, and Bluetooth when
 * 'BLUETOOTH_ENABLE' is set, are registered by QMK. Auto-detection checks registered hosts after those, in
 * registration order.
 *
 * \param host The host ID: a predefined one such as 'CONNECTION_HOST_2P4GHZ', or 'CONNECTION_HOST_CUSTOM' + n.
 * \param driver The driver for the host. It must stay valid; QMK keeps the pointer.
 * \return 'false' if the host is already available, is 'CONNECTION_HOST_AUTO' or 'CONNECTION_HOST_NONE', or
 *         'CONNECTION_MAX_HOSTS' hosts are already registered.
 */
bool connection_register_host(connection_host_t host, host_driver_t *driver);

/**
 * \brief Check whether this firmware provides a host. 'CONNECTION_HOST_AUTO' and 'CONNECTION_HOST_NONE' are always available.
 *
 * \param host The host to check.
 * \return 'true' if the host can be selected.
 */
bool connection_host_is_available(connection_host_t host);

/**
 * \brief Get the driver that sends reports to a host.
 *
 * \param host The host to look up.
 * \return The host's driver, or NULL if the host isn't available (or is 'CONNECTION_HOST_AUTO' or 'CONNECTION_HOST_NONE').
 */
host_driver_t *connection_get_host_driver(connection_host_t host);

/**
 * \brief Get currently configured host. Does not resolve 'CONNECTION_HOST_AUTO'.
 *
 * \return 'connection_host_t' of the configured host.
 */
connection_host_t connection_get_host_raw(void);

/**
 * \brief Get current active host.
 *
 * \return 'connection_host_t' of the configured host.
 */
connection_host_t connection_auto_detect_host(void);

/**
 * \brief Get currently configured host. Resolves 'CONNECTION_HOST_AUTO' using 'connection_auto_detect_host()'.
 *
 * \return 'connection_host_t' of the configured host.
 */
connection_host_t connection_get_host(void);

/**
 * \brief Get current host. New state is not written to EEPROM.
 *
 * \param host The host to configure.
 */
void connection_set_host_noeeprom(connection_host_t host);

/**
 * \brief Get current host.
 *
 * \param host The host to configure.
 */
void connection_set_host(connection_host_t host);

/**
 * \brief Move to the next potential host. New state is not written to EEPROM.
 *
 */
void connection_next_host_noeeprom(void);

/**
 * \brief Move to the next potential host.
 *
 */
void connection_next_host(void);

/**
 * \brief Move to the previous potential host. New state is not written to EEPROM.
 *
 */
void connection_prev_host_noeeprom(void);

/**
 * \brief Move to the previous potential host.
 *
 */
void connection_prev_host(void);

/**
 * \brief Get a host's current profile, see 'host_driver_t.get_profile'.
 *
 * \param host The host, e.g. 'CONNECTION_HOST_BLUETOOTH'.
 * \return The profile, numbered from 0; 0 if the host has no profiles.
 */
uint8_t connection_get_profile(connection_host_t host);

/**
 * \brief Select one of a host's profiles. Ignored if the host doesn't have that profile.
 *
 * \param host The host, e.g. 'CONNECTION_HOST_BLUETOOTH'.
 * \param profile The profile, numbered from 0.
 */
void connection_set_profile(connection_host_t host, uint8_t profile);

/**
 * \brief Select a host's next profile, wrapping around.
 *
 * \param host The host, e.g. 'CONNECTION_HOST_BLUETOOTH'.
 */
void connection_next_profile(connection_host_t host);

/**
 * \brief Select a host's previous profile, wrapping around.
 *
 * \param host The host, e.g. 'CONNECTION_HOST_BLUETOOTH'.
 */
void connection_prev_profile(connection_host_t host);

/**
 * \brief Forget the pairing of a host's current profile. Ignored if the host doesn't support it.
 *
 * \param host The host, e.g. 'CONNECTION_HOST_BLUETOOTH'.
 */
void connection_unpair(connection_host_t host);

// Start pairing only if the requested host is already active.
bool connection_pair(connection_host_t host);

// Active link only. UNKNOWN means the driver cannot tell.
connection_link_state_t connection_get_link_state(void);

#ifdef CONNECTION_INDICATOR_ENABLE
// Draw the current wireless host's indicator. Pass NO_LED for unmapped hosts.
// True throughout a blink, including the dark phase.
bool connection_indicator_render(uint8_t led);
void connection_indicator_reset(void);
#endif

/**
 * \brief Report whether a host's computer is asleep, e.g. USB suspend, or a dongle reporting its computer's state.
 *
 * \param host The host.
 * \param suspended Whether the computer is asleep.
 */
void connection_host_suspended(connection_host_t host, bool suspended);

/**
 * \brief Whether a host last reported its computer asleep.
 *
 * \param host The host.
 * \return true if the host reported its computer asleep.
 */
bool connection_host_is_suspended(connection_host_t host);

/**
 * \brief Keyboard hook called when a host stops being the active host, after its keys have been released.
 *
 * \param host The host that was active.
 */
void host_disconnect_active_driver_kb(connection_host_t host);

/**
 * \brief User hook called when a host stops being the active host, after its keys have been released.
 *
 * \param host The host that was active.
 */
void host_disconnect_active_driver_user(connection_host_t host);

/**
 * \brief Keyboard hook called when a host has become the active host.
 *
 * \param host The new active host.
 */
void host_connect_active_driver_kb(connection_host_t host);

/**
 * \brief User hook called when a host has become the active host.
 *
 * \param host The new active host.
 */
void host_connect_active_driver_user(connection_host_t host);

/**
 * \brief user hook called when changing configured host
 *
 */
void connection_host_changed_user(connection_host_t host);

/**
 * \brief keyboard hook called when changing configured host
 *
 */
void connection_host_changed_kb(connection_host_t host);
