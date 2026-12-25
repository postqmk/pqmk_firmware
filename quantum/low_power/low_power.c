// Copyright 2026 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

#include <stdbool.h>
#include "low_power.h"
#include "connection.h"
#include "keyboard.h"
#include "matrix.h"
#include "suspend.h"
#include "timer.h"
#include "usb_util.h"
#ifdef CONFIRMATION_ENABLE
#    include "confirmation/confirmation.h"
#endif
#ifdef PQP_ENABLE
#    include "pqp/pqp.h"
#endif

#ifndef LOW_POWER_SLEEP_TIMEOUT
#    define LOW_POWER_SLEEP_TIMEOUT 300000
#endif

#ifdef LOW_POWER_RUNTIME_CONFIG
static uint32_t         sleep_timeout = LOW_POWER_SLEEP_TIMEOUT;
static low_power_wake_t last_wake;

uint32_t low_power_get_sleep_timeout(void) {
    return sleep_timeout;
}

void low_power_set_sleep_timeout(uint32_t ms) {
    sleep_timeout = ms;
}

low_power_wake_t low_power_last_wake_reason(void) {
    return last_wake;
}
#else
#    define low_power_get_sleep_timeout() LOW_POWER_SLEEP_TIMEOUT
#endif

#ifndef LOW_POWER_MAX_WAKE_PINS
#    define LOW_POWER_MAX_WAKE_PINS 8
#endif

#ifndef LOW_POWER_BUSY_TIMEOUT
#    define LOW_POWER_BUSY_TIMEOUT 500
#endif

#ifndef LOW_POWER_CHECK_TIME
#    define LOW_POWER_CHECK_TIME 200
#endif

#ifndef LOW_POWER_WAKE_HOST_TIMEOUT
#    define LOW_POWER_WAKE_HOST_TIMEOUT 3000
#endif

void last_matrix_activity_trigger(void);

typedef struct wake_pin_t {
    pin_t            pin;
    low_power_edge_t edge;
    uint8_t          flags;
    bool             state; // Last level seen while sleeping
} wake_pin_t;

static wake_pin_t wake_pins[LOW_POWER_MAX_WAKE_PINS];
static uint8_t    wake_pin_count = 0;
static pin_t      last_wake_pin  = NO_PIN;

static low_power_level_t level           = LOW_POWER_ACTIVE;
static low_power_level_t requested       = LOW_POWER_ACTIVE;
static bool              wakeup_pending  = false;
static uint8_t           inhibitors      = 0;
static uint32_t          wake_host_time  = 0; // When the keyboard went to sleep, or last asked the computer to wake up
static uint32_t          wake_asked_time = 0; // When a key first asked the sleeping computer to wake up
static bool              wake_asked      = false;
static connection_host_t sleep_host      = CONNECTION_HOST_NONE;
static bool              host_was_asleep = false; // The active host's computer was asleep while the keyboard slept
static uint32_t          stop_time       = 0;     // When the keyboard decided to stop, or last woke without waking up
static bool              checking        = false; // Running for a while after a wake-up that didn't wake the keyboard

__attribute__((weak)) void low_power_enter_user(low_power_level_t level) {}
__attribute__((weak)) void low_power_enter_kb(low_power_level_t level) {
    low_power_enter_user(level);
}

__attribute__((weak)) void low_power_exit_user(low_power_level_t level, low_power_wake_t reason) {}
__attribute__((weak)) void low_power_exit_kb(low_power_level_t level, low_power_wake_t reason) {
    low_power_exit_user(level, reason);
}

__attribute__((weak)) bool low_power_wake_check_user(pin_t pin) {
    return false;
}
__attribute__((weak)) bool low_power_wake_check_kb(pin_t pin) {
    return low_power_wake_check_user(pin);
}

// QMK's standard matrix provides these; see quantum/matrix.c.
__attribute__((weak)) void low_power_matrix_arm(void) {}
__attribute__((weak)) void low_power_matrix_disarm(void) {}

// Platforms that can stop the MCU provide these.
__attribute__((weak)) bool platform_low_power_stop_supported(void) {
    return false;
}
__attribute__((weak)) void  platform_low_power_arm(pin_t pin, low_power_edge_t edge) {}
__attribute__((weak)) pin_t platform_low_power_stop(void) {
    return NO_PIN;
}

void low_power_matrix_wake_line(pin_t pin, low_power_edge_t edge) {
    platform_low_power_arm(pin, edge);
}

bool low_power_wake_pin(pin_t pin, low_power_edge_t edge, uint8_t flags) {
    if (pin == NO_PIN || wake_pin_count >= LOW_POWER_MAX_WAKE_PINS) {
        return false;
    }
    wake_pins[wake_pin_count++] = (wake_pin_t){.pin = pin, .edge = edge, .flags = flags};
    return true;
}

pin_t low_power_wake_pin_get(void) {
    return last_wake_pin;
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
    return platform_low_power_stop_supported() ? LOW_POWER_OFF : LOW_POWER_SLEEP;
}

static low_power_level_t supported_level(low_power_level_t wanted) {
    low_power_level_t deepest = deepest_level();
    return wanted > deepest ? deepest : wanted;
}

// Whether there was input after a point in time.
static bool input_since(uint32_t time) {
    return last_input_activity_elapsed() < timer_elapsed32(time);
}

// Whether a key went down after a point in time. A release alone doesn't count: the key that asked for a stop is
// let go of after it.
static bool key_pressed_since(uint32_t time) {
    if (last_matrix_activity_elapsed() >= timer_elapsed32(time)) {
        return false;
    }
    for (uint8_t row = 0; row < MATRIX_ROWS; row++) {
        if (matrix_get_row(row)) {
            return true;
        }
    }
    return false;
}

// A configured USB host powers the keyboard, so sleeping on idle saves nothing. Not without a cable, though. Check
// this last: reading USB_VBUS_PIN takes a few microseconds.
static bool powered_by_host(connection_host_t host) {
    if (host != CONNECTION_HOST_USB || !usb_vbus_state()) {
        return false;
    }
    host_driver_t *driver = connection_get_host_driver(host);
    return driver && (!driver->is_connected || driver->is_connected());
}

// Whether to stop the MCU on idle. Not while USB is the active host with a cable plugged in: stopping would take USB
// down with it. Without a cable (usb_vbus_state(), from USB_VBUS_PIN), the keyboard runs on its battery like on a
// wireless host; boards that can't tell say there's always a cable.
static bool stop_on_idle(connection_host_t host) {
    return deepest_level() >= LOW_POWER_STOP && (LOW_POWER_STOP_TIMEOUT != 0) && !inhibitors && last_input_activity_elapsed() >= LOW_POWER_STOP_TIMEOUT && (host != CONNECTION_HOST_USB || !usb_vbus_state());
}

// Tell the host that was active when the keyboard went to sleep about a new level.
static void notify_host(low_power_level_t new_level) {
    host_driver_t *driver = connection_get_host_driver(sleep_host);
    if (driver && driver->low_power) {
        driver->low_power(new_level);
    }
}

static bool host_busy(void) {
    host_driver_t *driver = connection_get_host_driver(sleep_host);
    return driver && driver->busy && driver->busy();
}

// In LOW_POWER_SLEEP the pins are polled. Not 'LOW_POWER_WAKE_CHECK' pins: their owner is running, and can call
// low_power_wakeup() itself.
static bool polled(const wake_pin_t *wake_pin) {
    return !(wake_pin->flags & LOW_POWER_WAKE_CHECK);
}

static void snapshot_wake_pins(void) {
    for (uint8_t i = 0; i < wake_pin_count; i++) {
        if (polled(&wake_pins[i])) {
            wake_pins[i].state = gpio_read_pin(wake_pins[i].pin);
        }
    }
}

// The first polled pin that changed in the direction it wakes on, or NO_PIN.
static pin_t changed_wake_pin(void) {
    pin_t woken = NO_PIN;
    for (uint8_t i = 0; i < wake_pin_count; i++) {
        if (!polled(&wake_pins[i])) {
            continue;
        }
        bool state = gpio_read_pin(wake_pins[i].pin);
        if (state == wake_pins[i].state) {
            continue;
        }
        wake_pins[i].state = state;

        low_power_edge_t edge = wake_pins[i].edge;
        if (woken == NO_PIN && (edge == LOW_POWER_EDGE_BOTH || (edge == LOW_POWER_EDGE_RISING) == state)) {
            woken = wake_pins[i].pin;
        }
    }
    return woken;
}

static void enter_sleep(connection_host_t host, bool host_asleep) {
#ifdef CONFIRMATION_ENABLE
    confirmation_cancel_upload(); // also done by suspend_power_down_quantum(); here for every level change
#endif
    level           = LOW_POWER_SLEEP;
    wake_host_time  = timer_read32();
    sleep_host      = host;
    host_was_asleep = host_asleep;
    wake_asked      = false;
    snapshot_wake_pins();

    suspend_power_down_quantum();
    notify_host(LOW_POWER_SLEEP);
    low_power_enter_kb(LOW_POWER_SLEEP);
}

static void enter_stop(low_power_level_t new_level) {
#ifdef CONFIRMATION_ENABLE
    confirmation_cancel_upload();
#endif
    level     = new_level;
    stop_time = timer_read32();
    checking  = false;
    notify_host(new_level);
    low_power_enter_kb(new_level);
}

// From LOW_POWER_STOP or LOW_POWER_OFF back to LOW_POWER_SLEEP.
static void leave_stop(low_power_wake_t reason) {
#ifdef CONFIRMATION_ENABLE
    confirmation_cancel_upload();
#endif
    low_power_level_t old_level = level;
    level                       = LOW_POWER_SLEEP;
    checking                    = false;
    snapshot_wake_pins();
    notify_host(LOW_POWER_SLEEP);
#ifdef LOW_POWER_RUNTIME_CONFIG
    last_wake = reason;
#endif
    low_power_exit_kb(old_level, reason);
}

// From any level back to LOW_POWER_ACTIVE.
static void leave(low_power_wake_t reason) {
#ifdef CONFIRMATION_ENABLE
    confirmation_cancel_upload();
#endif
    if (level >= LOW_POWER_STOP) {
        leave_stop(reason);
    }
    level      = LOW_POWER_ACTIVE;
    wake_asked = false;

    if (reason == LOW_POWER_WAKE_HOST) {
        // The computer slept or the host changed: forget keys it may never see released.
        suspend_wakeup_init();
    } else {
        suspend_wakeup_init_quantum();
    }
    // Awake for a full idle timeout, whatever woke it.
    last_matrix_activity_trigger();
    notify_host(LOW_POWER_ACTIVE);
#ifdef LOW_POWER_RUNTIME_CONFIG
    last_wake = reason;
#endif
    low_power_exit_kb(LOW_POWER_SLEEP, reason);
}

#ifdef LOW_POWER_LOW_BATTERY_TIMEOUT
#    include "battery_driver.h"
_Static_assert(LOW_POWER_LOW_BATTERY_TIMEOUT > 0 && LOW_POWER_LOW_BATTERY_PERCENT >= 0 && LOW_POWER_LOW_BATTERY_PERCENT <= 100, "Invalid low battery policy");

// Sample only once the shorter idle timeout expires. A stale cached
// percentage must never force Stop after the gauge stops answering.
static bool low_battery_idle(void) {
    if (last_input_activity_elapsed() < LOW_POWER_LOW_BATTERY_TIMEOUT) return false;
#    ifndef LOW_POWER_INHIBIT_ON_USB
    if (usb_vbus_state()) return false;
#    endif
#    ifdef PQP_ENABLE
    if (pqp_transaction_active() || pqp_watching()) return false;
#    endif
    return battery_driver_sample_percent() <= LOW_POWER_LOW_BATTERY_PERCENT;
}
#endif

static bool held_keys_block_idle(void) {
#ifdef LOW_POWER_KEEP_AWAKE_WHILE_HELD
    return matrix_any_key_pressed();
#else
    return false;
#endif
}

static void active_task(connection_host_t host, bool host_asleep) {
    low_power_level_t target = supported_level(requested);
    requested                = LOW_POWER_ACTIVE;

    if (target == LOW_POWER_ACTIVE && !inhibitors) {
#ifdef LOW_POWER_INHIBIT_ON_USB
        // Avoid both 32-bit activity checks on every externally powered scan.
        if (usb_vbus_state()) return;
#endif
        uint32_t timeout = low_power_get_sleep_timeout();
#ifdef LOW_POWER_LOW_BATTERY_TIMEOUT
        if (low_battery_idle()) {
            target = supported_level(LOW_POWER_STOP);
        } else
#endif
        if (host_asleep) {
            target = LOW_POWER_SLEEP;
        } else if (timeout && last_input_activity_elapsed() >= timeout && !powered_by_host(host)) {
#ifdef PQP_ENABLE
            // A transfer can outlast the idle timer. Host suspend and explicit requests still win.
            if (pqp_transaction_active() || pqp_watching()) return;
#endif
            target = LOW_POWER_SLEEP;
        }
        // Only check the matrix on a possible transition. Explicit
        // requests still take precedence over idle policy.
        if (target != LOW_POWER_ACTIVE && held_keys_block_idle()) return;
    }

    if (target != LOW_POWER_ACTIVE) {
        enter_sleep(host, host_asleep);
        if (target >= LOW_POWER_STOP) {
            enter_stop(target);
        }
    }
}

static void sleep_task(connection_host_t host, bool host_asleep) {
    low_power_level_t target = supported_level(requested);
    requested                = LOW_POWER_ACTIVE;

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

    pin_t pin = changed_wake_pin();
    if (pin != NO_PIN) {
        last_wake_pin = pin;
        leave(LOW_POWER_WAKE_PIN);
        return;
    }

    if (input_since(wake_host_time)) {
        if (!host_asleep) {
            leave(LOW_POWER_WAKE_MATRIX);
            return;
        }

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

    if (target >= LOW_POWER_STOP) {
        enter_stop(target);
#ifdef LOW_POWER_INHIBIT_ON_USB
    } else if (usb_vbus_state()) {
        leave(LOW_POWER_WAKE_REQUEST);
#endif
    } else if (held_keys_block_idle()) {
        leave(LOW_POWER_WAKE_REQUEST);
#ifdef LOW_POWER_LOW_BATTERY_TIMEOUT
    } else if (!inhibitors && deepest_level() >= LOW_POWER_STOP && low_battery_idle()) {
        enter_stop(LOW_POWER_STOP);
#endif
    } else if (stop_on_idle(host)) {
        enter_stop(LOW_POWER_STOP);
    }
}

// Stop the MCU once, with the wake sources for the current level armed.
static pin_t stop_once(void) {
    if (level == LOW_POWER_STOP) {
        low_power_matrix_arm();
    }
    for (uint8_t i = 0; i < wake_pin_count; i++) {
        if (level == LOW_POWER_STOP || (wake_pins[i].flags & LOW_POWER_WAKE_OFF)) {
            platform_low_power_arm(wake_pins[i].pin, wake_pins[i].edge);
        }
    }

    pin_t pin = platform_low_power_stop();

    if (level == LOW_POWER_STOP) {
        low_power_matrix_disarm();
    }
    return pin;
}

// What a pin waking the MCU means; LOW_POWER_WAKE_NONE to stop again.
static low_power_wake_t wake_reason(pin_t pin) {
    if (pin == NO_PIN) {
        return LOW_POWER_WAKE_NONE;
    }
    for (uint8_t i = 0; i < wake_pin_count; i++) {
        if (wake_pins[i].pin != pin) {
            continue;
        }
        if (level == LOW_POWER_OFF && !(wake_pins[i].flags & LOW_POWER_WAKE_OFF)) {
            return LOW_POWER_WAKE_NONE;
        }
        if ((wake_pins[i].flags & LOW_POWER_WAKE_CHECK) && !low_power_wake_check_kb(pin)) {
            return LOW_POWER_WAKE_NONE;
        }
        return LOW_POWER_WAKE_PIN;
    }
    // Anything else armed is the matrix.
    return level == LOW_POWER_STOP ? LOW_POWER_WAKE_MATRIX : LOW_POWER_WAKE_NONE;
}

static void stop_task(connection_host_t host, bool host_asleep) {
    low_power_level_t target = supported_level(requested);
    requested                = LOW_POWER_ACTIVE;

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

    if (target > level) {
        enter_stop(target);
    }

    if (checking) {
        // Keys still count while checking, except when off.
        if (level == LOW_POWER_STOP && input_since(stop_time)) {
            leave_stop(LOW_POWER_WAKE_MATRIX);
            return;
        }
        if (timer_elapsed32(stop_time) < LOW_POWER_CHECK_TIME) {
            return;
        }
        checking  = false;
        stop_time = timer_read32();
    }

    // A key that went down while waiting for the host would be down when the pins are armed, and a key that is
    // down can't wake the MCU.
    if (level == LOW_POWER_STOP && key_pressed_since(stop_time)) {
        leave_stop(LOW_POWER_WAKE_MATRIX);
        return;
    }

    // Let the host finish what it's doing, e.g. messages to a module.
    if (host_busy() && timer_elapsed32(stop_time) < LOW_POWER_BUSY_TIMEOUT) {
        return;
    }

    pin_t            pin    = stop_once();
    low_power_wake_t reason = wake_reason(pin);
    if (reason == LOW_POWER_WAKE_NONE) {
        // Keep running for a while, e.g. for a driver to read what woke the MCU, then stop again.
        checking  = true;
        stop_time = timer_read32();
        return;
    }

    last_wake_pin = reason == LOW_POWER_WAKE_PIN ? pin : NO_PIN;

    if (reason == LOW_POWER_WAKE_MATRIX) {
        // Back to sleeping, with the key counted as input: that wakes the keyboard, or the computer if it's asleep.
        leave_stop(reason);
        last_matrix_activity_trigger();
        return;
    }

    leave(reason);
}

void low_power_task(void) {
    connection_host_t host        = connection_get_host();
    bool              host_asleep = connection_host_is_suspended(host);

    if (level == LOW_POWER_ACTIVE) {
        wakeup_pending = false;
        active_task(host, host_asleep);
    } else if (level == LOW_POWER_SLEEP) {
        sleep_task(host, host_asleep);
    } else {
        stop_task(host, host_asleep);
    }
}
