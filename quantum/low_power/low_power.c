// Copyright 2026 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

#include <stdbool.h>
#include "low_power.h"
#include "connection.h"
#include "keyboard.h"
#include "suspend.h"
#include "timer.h"

#ifndef LOW_POWER_SLEEP_TIMEOUT
#    define LOW_POWER_SLEEP_TIMEOUT 300000
#endif

#ifndef LOW_POWER_WAKE_HOST_TIMEOUT
#    define LOW_POWER_WAKE_HOST_TIMEOUT 3000
#endif

static low_power_level_t level           = LOW_POWER_ACTIVE;
static low_power_level_t requested       = LOW_POWER_ACTIVE;
static bool              wakeup_pending  = false;
static uint8_t           inhibitors      = 0;
static uint32_t          sleep_time      = 0; // When the keyboard went to sleep
static uint32_t          wake_host_time  = 0; // When the computer was last asked to wake up
static uint32_t          wake_asked_time = 0; // When a key first asked the sleeping computer to wake up
static bool              wake_asked      = false;
static connection_host_t sleep_host      = CONNECTION_HOST_NONE;
static bool              host_was_asleep = false; // The active host's computer was asleep while the keyboard slept

__attribute__((weak)) void low_power_enter_user(low_power_level_t level) {}
__attribute__((weak)) void low_power_enter_kb(low_power_level_t level) {
    low_power_enter_user(level);
}

__attribute__((weak)) void low_power_exit_user(low_power_level_t level, low_power_wake_t reason) {}
__attribute__((weak)) void low_power_exit_kb(low_power_level_t level, low_power_wake_t reason) {
    low_power_exit_user(level, reason);
}

low_power_level_t low_power_get_level(void) {
    return level;
}

void low_power_request(low_power_level_t new_level) {
    requested = new_level;
}

void low_power_inhibit(void) {
    if (inhibitors < UINT8_MAX) {
        inhibitors++;
    }
}

void low_power_release(void) {
    if (inhibitors) {
        inhibitors--;
    }
}

void low_power_wakeup(void) {
    wakeup_pending = true;
}

// The deepest level this platform supports.
static low_power_level_t deepest_level(void) {
    return LOW_POWER_SLEEP;
}

// Whether there was input after a point in time.
static bool input_since(uint32_t time) {
    return last_input_activity_elapsed() < timer_elapsed32(time);
}

// A configured USB host powers the keyboard, so sleeping on idle saves nothing.
static bool powered_by_host(connection_host_t host) {
    if (host != CONNECTION_HOST_USB) {
        return false;
    }
    host_driver_t *driver = connection_get_host_driver(host);
    return driver && (!driver->is_connected || driver->is_connected());
}

static void enter(low_power_level_t new_level, connection_host_t host, bool host_asleep) {
    if (new_level > deepest_level()) {
        new_level = deepest_level();
    }

    level           = new_level;
    sleep_time      = timer_read32();
    wake_host_time  = sleep_time;
    sleep_host      = host;
    host_was_asleep = host_asleep;
    wake_asked      = false;

    suspend_power_down_quantum();
    low_power_enter_kb(level);
}

static void leave(low_power_wake_t reason) {
    low_power_level_t old_level = level;
    level                       = LOW_POWER_ACTIVE;
    wake_asked                  = false;

    if (reason == LOW_POWER_WAKE_HOST) {
        // The computer slept or the host changed: forget keys it may never see released.
        suspend_wakeup_init();
    } else {
        suspend_wakeup_init_quantum();
    }
    low_power_exit_kb(old_level, reason);
}

static void active_task(connection_host_t host, bool host_asleep) {
    low_power_level_t target = requested;
    requested                = LOW_POWER_ACTIVE;

    if (target == LOW_POWER_ACTIVE && !inhibitors) {
        if (host_asleep) {
            target = LOW_POWER_SLEEP;
        } else if (LOW_POWER_SLEEP_TIMEOUT && !powered_by_host(host) && last_input_activity_elapsed() >= LOW_POWER_SLEEP_TIMEOUT) {
            target = LOW_POWER_SLEEP;
        }
    }

    if (target != LOW_POWER_ACTIVE) {
        enter(target, host, host_asleep);
    }
}

static void sleep_task(connection_host_t host, bool host_asleep) {
    requested = LOW_POWER_ACTIVE;

    if (wakeup_pending) {
        wakeup_pending = false;
        leave(LOW_POWER_WAKE_REQUEST);
        return;
    }

    if (host != sleep_host || (host_was_asleep && !host_asleep)) {
        leave(LOW_POWER_WAKE_HOST);
        return;
    }
    host_was_asleep |= host_asleep;

    // A key asked the computer to wake up, but its host never reported it resuming. A dongle can report a suspend
    // without a resume, e.g. around the USB reset when the OS takes over after waking. Trust the key: wake up, and
    // forget the stale state so the keyboard doesn't fall straight back asleep.
    if (wake_asked && host_asleep && timer_elapsed32(wake_asked_time) >= LOW_POWER_WAKE_HOST_TIMEOUT) {
        connection_host_suspended(host, false);
        leave(LOW_POWER_WAKE_MATRIX);
        return;
    }

    if (!input_since(wake_host_time)) {
        return;
    }

    if (host_asleep) {
        // The keyboard wakes when the computer does.
        if (!wake_asked) {
            wake_asked      = true;
            wake_asked_time = timer_read32();
        }
        host_driver_t *driver = connection_get_host_driver(host);
        if (driver && driver->wake_host) {
            driver->wake_host();
        }
        wake_host_time = timer_read32();
        return;
    }

    leave(LOW_POWER_WAKE_MATRIX);
}

void low_power_task(void) {
    connection_host_t host        = connection_get_host();
    bool              host_asleep = connection_host_is_suspended(host);

    if (level == LOW_POWER_ACTIVE) {
        wakeup_pending = false;
        active_task(host, host_asleep);
    } else {
        sleep_task(host, host_asleep);
    }
}
