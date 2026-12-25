// Copyright 2026 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "gpio.h"

#ifndef LOW_POWER_STOP_TIMEOUT
#    define LOW_POWER_STOP_TIMEOUT 600000
#endif

/**
 * \enum low_power_level_t
 *
 * How deeply the keyboard sleeps. Each level does everything the previous one does.
 */
typedef enum low_power_level_t {
    LOW_POWER_ACTIVE = 0, // Normal operation
    LOW_POWER_SLEEP,      // suspend_power_down(): lighting and the like off, all tasks keep running
    LOW_POWER_STOP,       // The MCU stops, woken by registered wake sources
    LOW_POWER_OFF,        // As LOW_POWER_STOP, for an empty battery or a power key
} low_power_level_t;

/**
 * \enum low_power_wake_t
 *
 * What woke the keyboard.
 */
typedef enum low_power_wake_t {
    LOW_POWER_WAKE_NONE = 0,
    LOW_POWER_WAKE_MATRIX,  // A key, or other input
    LOW_POWER_WAKE_PIN,     // A registered wake pin
    LOW_POWER_WAKE_HOST,    // The active host's computer resumed, or another host became active
    LOW_POWER_WAKE_REQUEST, // low_power_wakeup()
} low_power_wake_t;

/**
 * \enum low_power_edge_t
 *
 * Which change on a wake pin wakes the keyboard.
 */
typedef enum low_power_edge_t {
    LOW_POWER_EDGE_FALLING,
    LOW_POWER_EDGE_RISING,
    LOW_POWER_EDGE_BOTH,
} low_power_edge_t;

/**
 * Flags for low_power_wake_pin().
 */
enum {
    LOW_POWER_WAKE_OFF   = (1 << 0), // Also wake from LOW_POWER_OFF
    LOW_POWER_WAKE_CHECK = (1 << 1), // Ask low_power_wake_check_kb() whether to wake up
};

/**
 * \brief The current level.
 */
low_power_level_t low_power_get_level(void);

#ifdef LOW_POWER_IDLE_ON_SLEEP
// Wait for an interrupt between foreground passes. Must return in time
// to service the next poll and leave the matrix ready for scanning.
void platform_low_power_idle(void);
#endif

#ifdef LOW_POWER_RUNTIME_CONFIG
// Volatile idle timeout in ms. Zero disables idle sleep.
uint32_t         low_power_get_sleep_timeout(void);
void             low_power_set_sleep_timeout(uint32_t ms);
low_power_wake_t low_power_last_wake_reason(void);
#endif

/**
 * \brief Go to a level at the next opportunity, e.g. 'LOW_POWER_OFF' when the battery is empty.
 *
 * Levels deeper than the platform supports go to the deepest supported level. Requests are honoured even while
 * low_power_inhibit() is in effect.
 *
 * \param level The level to go to.
 */
void low_power_request(low_power_level_t level);

/**
 * \brief Don't sleep on idle or because the active host's computer is asleep, until low_power_release().
 *
 * Calls nest: each low_power_inhibit() needs a matching low_power_release().
 */
void low_power_inhibit(void);

/**
 * \brief Undo one low_power_inhibit().
 */
void low_power_release(void);

/**
 * \brief Return to 'LOW_POWER_ACTIVE' at the next opportunity, e.g. from a driver event.
 */
void low_power_wakeup(void);

/**
 * \brief Wake from 'LOW_POWER_STOP' (and with 'LOW_POWER_WAKE_OFF', from 'LOW_POWER_OFF') when a pin changes.
 *
 * The pin must already be configured as an input. Up to 'LOW_POWER_MAX_WAKE_PINS' pins can be registered.
 *
 * \param pin The pin.
 * \param edge Which change wakes the keyboard.
 * \param flags 'LOW_POWER_WAKE_OFF', 'LOW_POWER_WAKE_CHECK' or 0.
 * \return false if the pin couldn't be registered.
 */
bool low_power_wake_pin(pin_t pin, low_power_edge_t edge, uint8_t flags);

/**
 * \brief The registered pin that last woke the keyboard, or 'NO_PIN'.
 */
pin_t low_power_wake_pin_get(void);

/**
 * \brief Called from the keyboard task.
 */
void low_power_task(void);

/**
 * \brief Keyboard hook called after the keyboard entered a deeper level.
 *
 * \param level The new level.
 */
void low_power_enter_kb(low_power_level_t level);

/**
 * \brief User hook called after the keyboard entered a deeper level.
 *
 * \param level The new level.
 */
void low_power_enter_user(low_power_level_t level);

/**
 * \brief Keyboard hook called after the keyboard left a level for a shallower one.
 *
 * \param level The level it left.
 * \param reason What woke it.
 */
void low_power_exit_kb(low_power_level_t level, low_power_wake_t reason);

/**
 * \brief User hook called after the keyboard left a level for a shallower one.
 *
 * \param level The level it left.
 * \param reason What woke it.
 */
void low_power_exit_user(low_power_level_t level, low_power_wake_t reason);

/**
 * \brief Keyboard hook: whether a 'LOW_POWER_WAKE_CHECK' pin should wake the keyboard.
 *
 * \param pin The pin that changed.
 * \return false to go straight back to sleep.
 */
bool low_power_wake_check_kb(pin_t pin);

/**
 * \brief User hook: whether a 'LOW_POWER_WAKE_CHECK' pin should wake the keyboard.
 *
 * \param pin The pin that changed.
 * \return false to go straight back to sleep.
 */
bool low_power_wake_check_user(pin_t pin);

/**
 * \brief Prepare the matrix so any key wakes the keyboard, with low_power_matrix_wake_line() for each line to watch.
 *
 * Provided for QMK's standard matrix; keyboards with a custom matrix can implement it.
 */
void low_power_matrix_arm(void);

/**
 * \brief Restore the matrix after low_power_matrix_arm().
 */
void low_power_matrix_disarm(void);

/**
 * \brief For low_power_matrix_arm(): wake when a matrix line changes.
 *
 * \param pin The pin.
 * \param edge Which change wakes the keyboard.
 */
void low_power_matrix_wake_line(pin_t pin, low_power_edge_t edge);

/**
 * \brief Platform: whether 'LOW_POWER_STOP' and 'LOW_POWER_OFF' are supported.
 */
bool platform_low_power_stop_supported(void);

/**
 * \brief Platform: wake the next platform_low_power_stop() when a pin changes.
 *
 * \param pin The pin.
 * \param edge Which change wakes the MCU.
 */
void platform_low_power_arm(pin_t pin, low_power_edge_t edge);

/**
 * \brief Platform: stop the MCU until an armed pin changes, then restore clocks and peripherals and disarm all pins.
 *
 * \return The pin that woke the MCU, or 'NO_PIN' if something else did.
 */
pin_t platform_low_power_stop(void);
