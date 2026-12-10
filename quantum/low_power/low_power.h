// Copyright 2026 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdint.h>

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
 * \brief The current level.
 */
low_power_level_t low_power_get_level(void);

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
 * \brief Keyboard hook called after the keyboard returned to 'LOW_POWER_ACTIVE'.
 *
 * \param level The level it returned from.
 * \param reason What woke it.
 */
void low_power_exit_kb(low_power_level_t level, low_power_wake_t reason);

/**
 * \brief User hook called after the keyboard returned to 'LOW_POWER_ACTIVE'.
 *
 * \param level The level it returned from.
 * \param reason What woke it.
 */
void low_power_exit_user(low_power_level_t level, low_power_wake_t reason);
