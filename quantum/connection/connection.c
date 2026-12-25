// Copyright 2025 QMK
// SPDX-License-Identifier: GPL-2.0-or-later
#include "connection.h"
#include "eeconfig.h"
#include "host.h"
#include "util.h"
#ifdef CONFIRMATION_ENABLE
#    include "confirmation/confirmation.h"
#endif

#ifdef BLUETOOTH_ENABLE
#    include "bluetooth.h"
#endif

// ======== DEPRECATED DEFINES - DO NOT USE ========
#ifdef OUTPUT_DEFAULT
#    undef CONNECTION_HOST_DEFAULT
#    define CONNECTION_HOST_DEFAULT OUTPUT_DEFAULT
#endif

__attribute__((weak)) void set_output_user(uint8_t output) {}
// ========

#define CONNECTION_HOST_INVALID 0xFF

#ifndef CONNECTION_HOST_DEFAULT
#    define CONNECTION_HOST_DEFAULT CONNECTION_HOST_AUTO
#endif

typedef struct connection_host_entry_t {
    connection_host_t host;
    host_driver_t    *driver; // NULL: the USB stack's driver, see host_set_driver()
} connection_host_entry_t;

// Hosts provided by QMK, in auto-detection priority order. Keyboard-registered hosts follow.
static const connection_host_entry_t core_hosts[] = {
    {CONNECTION_HOST_USB, NULL},
#ifdef BLUETOOTH_ENABLE
    {CONNECTION_HOST_BLUETOOTH, &bluetooth_driver},
#endif
};

#define CORE_HOST_COUNT ARRAY_SIZE(core_hosts)

static connection_host_entry_t kb_hosts[CONNECTION_MAX_HOSTS];
static uint8_t                 kb_host_count = 0;

static uint8_t host_count(void) {
    return CORE_HOST_COUNT + kb_host_count;
}

// Core hosts first, then keyboard-registered hosts; callers keep index < host_count().
static const connection_host_entry_t *host_at(uint8_t index) {
    return index < CORE_HOST_COUNT ? &core_hosts[index] : &kb_hosts[index - CORE_HOST_COUNT];
}

// Bit per host table index: whether the host reported its computer asleep.
static uint32_t suspended_hosts = 0;
STATIC_ASSERT(CORE_HOST_COUNT + CONNECTION_MAX_HOSTS <= 32, "Too many connection hosts to track their suspend state");

static uint8_t host_index(connection_host_t host) {
    // Search each table directly so the compiler knows its address space.
    for (uint8_t i = 0; i < CORE_HOST_COUNT; i++) {
        if (core_hosts[i].host == host) {
            return i;
        }
    }
    for (uint8_t i = 0; i < kb_host_count; i++) {
        if (kb_hosts[i].host == host) {
            return CORE_HOST_COUNT + i;
        }
    }
    return CONNECTION_HOST_INVALID;
}

bool connection_register_host(connection_host_t host, host_driver_t *driver) {
    if (!driver || host == CONNECTION_HOST_AUTO || host == CONNECTION_HOST_NONE || host == CONNECTION_HOST_INVALID) {
        return false;
    }
    if (host_index(host) != CONNECTION_HOST_INVALID || kb_host_count >= CONNECTION_MAX_HOSTS) {
        return false;
    }

    kb_hosts[kb_host_count++] = (connection_host_entry_t){.host = host, .driver = driver};
    return true;
}

bool connection_host_is_available(connection_host_t host) {
    return host == CONNECTION_HOST_AUTO || host == CONNECTION_HOST_NONE || host_index(host) != CONNECTION_HOST_INVALID;
}

host_driver_t *connection_get_host_driver(connection_host_t host) {
    uint8_t index = host_index(host);
    if (index == CONNECTION_HOST_INVALID) {
        return NULL;
    }
    host_driver_t *driver = host_at(index)->driver;
    return driver ? driver : host_get_driver();
}

// Hosts that next/prev cycle through: 'auto', then every available host.
#define CANDIDATE_COUNT (1 + host_count())

static connection_host_t candidate(uint8_t index) {
    return index == 0 ? CONNECTION_HOST_AUTO : host_at(index - 1)->host;
}

static connection_config_t config = {.desired_host = CONNECTION_HOST_INVALID};

void eeconfig_update_connection_default(void) {
    config.desired_host = CONNECTION_HOST_DEFAULT;

    eeconfig_update_connection(&config);
}

void connection_init(void) {
    eeconfig_read_connection(&config);
    if (config.desired_host == CONNECTION_HOST_INVALID) {
        eeconfig_update_connection_default();
    }
}

__attribute__((weak)) void connection_host_changed_user(connection_host_t host) {}
__attribute__((weak)) void connection_host_changed_kb(connection_host_t host) {}

static void handle_host_changed(void) {
#ifdef CONFIRMATION_ENABLE
    confirmation_cancel_upload(); // the upload may have come from the host the keyboard left
#endif
    connection_host_changed_user(config.desired_host);
    connection_host_changed_kb(config.desired_host);

    // TODO: Remove deprecated callback
    set_output_user(config.desired_host);
}

void connection_set_host_noeeprom(connection_host_t host) {
    if (config.desired_host == host || !connection_host_is_available(host)) {
        return;
    }

    config.desired_host = host;

    handle_host_changed();
}

void connection_set_host(connection_host_t host) {
    connection_set_host_noeeprom(host);

    eeconfig_update_connection(&config);
}

void connection_next_host_noeeprom(void) {
    uint8_t next = 0;
    for (uint8_t i = 0; i < CANDIDATE_COUNT; i++) {
        if (candidate(i) == config.desired_host) {
            next = i == CANDIDATE_COUNT - 1 ? 0 : i + 1;
            break;
        }
    }

    connection_set_host_noeeprom(candidate(next));
}

void connection_next_host(void) {
    connection_next_host_noeeprom();

    eeconfig_update_connection(&config);
}

void connection_prev_host_noeeprom(void) {
    uint8_t next = 0;
    for (uint8_t i = 0; i < CANDIDATE_COUNT; i++) {
        if (candidate(i) == config.desired_host) {
            next = i == 0 ? CANDIDATE_COUNT - 1 : i - 1;
            break;
        }
    }

    connection_set_host_noeeprom(candidate(next));
}

void connection_prev_host(void) {
    connection_prev_host_noeeprom();

    eeconfig_update_connection(&config);
}

connection_host_t connection_get_host_raw(void) {
    return config.desired_host;
}

connection_host_t connection_auto_detect_host(void) {
    for (uint8_t i = 0; i < host_count(); i++) {
        host_driver_t *driver = connection_get_host_driver(host_at(i)->host);
        if (driver && (!driver->is_connected || driver->is_connected())) {
            return host_at(i)->host;
        }
    }

    return CONNECTION_HOST_NONE;
}

connection_host_t connection_get_host(void) {
    connection_host_t host = config.desired_host;

    // A stored host that this firmware doesn't provide falls back to auto-detection.
    if (host == CONNECTION_HOST_AUTO || !connection_host_is_available(host)) {
        return connection_auto_detect_host();
    }
    return host;
}

static host_driver_t *profile_driver(connection_host_t host) {
    host_driver_t *driver = connection_get_host_driver(host);
    return (driver && driver->profile_count && driver->get_profile && driver->set_profile) ? driver : NULL;
}

uint8_t connection_get_profile(connection_host_t host) {
    host_driver_t *driver = profile_driver(host);
    return driver ? driver->get_profile() : 0;
}

void connection_set_profile(connection_host_t host, uint8_t profile) {
    host_driver_t *driver = profile_driver(host);
    if (driver && profile < driver->profile_count) {
#ifdef CONFIRMATION_ENABLE
        confirmation_cancel_upload();
#endif
        driver->set_profile(profile);
    }
}

void connection_next_profile(connection_host_t host) {
    host_driver_t *driver = profile_driver(host);
    if (driver) {
#ifdef CONFIRMATION_ENABLE
        confirmation_cancel_upload();
#endif
        uint8_t next = driver->get_profile() + 1;
        driver->set_profile(next < driver->profile_count ? next : 0);
    }
}

void connection_prev_profile(connection_host_t host) {
    host_driver_t *driver = profile_driver(host);
    if (driver) {
#ifdef CONFIRMATION_ENABLE
        confirmation_cancel_upload();
#endif
        uint8_t profile = driver->get_profile();
        driver->set_profile(profile ? profile - 1 : driver->profile_count - 1);
    }
}

void connection_host_suspended(connection_host_t host, bool suspended) {
    uint8_t index = host_index(host);
    if (index == CONNECTION_HOST_INVALID) {
        return;
    }
    if (suspended) {
#ifdef CONFIRMATION_ENABLE
        confirmation_cancel_upload();
#endif
        suspended_hosts |= (uint32_t)1 << index;
    } else {
        suspended_hosts &= ~((uint32_t)1 << index);
    }
}

bool connection_host_is_suspended(connection_host_t host) {
    uint8_t index = host_index(host);
    return index != CONNECTION_HOST_INVALID && (suspended_hosts & ((uint32_t)1 << index));
}

void connection_unpair(connection_host_t host) {
#ifdef CONFIRMATION_ENABLE
    confirmation_cancel_upload();
#endif
    host_driver_t *driver = connection_get_host_driver(host);
    if (driver && driver->unpair) {
        driver->unpair();
    }
}

bool connection_pair(connection_host_t host) {
    host_driver_t *driver = connection_get_host_driver(host);
    if (!driver || !driver->pair || driver != host_get_active_driver()) return false;
    driver->pair();
#ifdef CONNECTION_INDICATOR_ENABLE
    connection_indicator_reset();
#endif
    return true;
}

connection_link_state_t connection_get_link_state(void) {
    host_driver_t *driver = host_get_active_driver();
    if (!driver) return CONNECTION_LINK_UNKNOWN;
    if (driver->link_state) return driver->link_state();
    if (!driver->is_connected) return CONNECTION_LINK_UNKNOWN;
    return driver->is_connected() ? CONNECTION_LINK_CONNECTED : CONNECTION_LINK_SEARCHING;
}
