/* Copyright 2016 Jack Humbert
 * Copyright 2019 Drashna Jael're (@drashna, aka Christopher Courtney)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/* Author: Wojciech Siewierski < wojciech dot siewierski at onet dot pl > */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "action.h"

/* May be overridden with a custom value. Be aware that the effective
 * macro length is half of this value: each keypress is recorded twice
 * because of the down-event and up-event. This is not a bug, it's the
 * intended behavior.
 *
 * Usually it should be fine to set the macro size to at least 256 but
 * there have been reports of it being too much in some users' cases,
 * so 128 is considered a safe default.
 */
#ifndef DYNAMIC_MACRO_SIZE
#    define DYNAMIC_MACRO_SIZE 128
#endif

// Opt-in for matrix-only recorders. Store a seven-bit position and the
// press bit. Playback reconstructs a fresh event without tap or keycode data.
#ifdef DYNAMIC_MACRO_COMPACT
#    if MATRIX_ROWS * MATRIX_COLS > 128
#        error "DYNAMIC_MACRO_COMPACT needs at most 128 matrix positions"
#    endif
typedef uint8_t dynamic_macro_event_t;

static inline keyrecord_t dynamic_macro_unpack(dynamic_macro_event_t event) {
    uint8_t pos = event & 0x7f;
    return (keyrecord_t){.event = MAKE_KEYEVENT(pos / MATRIX_COLS, pos % MATRIX_COLS, event & 0x80)};
}
#else
typedef keyrecord_t dynamic_macro_event_t;
#endif

// DYNAMIC_MACRO_CUSTOM_PLAYBACK lets a keymap schedule playback outside
// process_record(). The exclusive end moves backwards for the second slot.
void dynamic_macro_play(dynamic_macro_event_t *macro_buffer, dynamic_macro_event_t *macro_end, int8_t direction);
void dynamic_macro_led_blink(void);
bool process_dynamic_macro(uint16_t keycode, keyrecord_t *record);
bool dynamic_macro_record_start_kb(int8_t direction);
bool dynamic_macro_record_start_user(int8_t direction);
bool dynamic_macro_play_kb(int8_t direction);
bool dynamic_macro_play_user(int8_t direction);
bool dynamic_macro_record_key_kb(int8_t direction, keyrecord_t *record);
bool dynamic_macro_record_key_user(int8_t direction, keyrecord_t *record);
bool dynamic_macro_record_end_kb(int8_t direction);
bool dynamic_macro_record_end_user(int8_t direction);
bool dynamic_macro_valid_key_kb(uint16_t keycode, keyrecord_t *record);
bool dynamic_macro_valid_key_user(uint16_t keycode, keyrecord_t *record);
void dynamic_macro_stop_recording(void);
#ifdef DYNAMIC_MACRO_ASYNC
#    if defined(DYNAMIC_MACRO_CUSTOM_PLAYBACK) || defined(DYNAMIC_MACRO_KEEP_ORIGINAL_LAYER_STATE)
#        error "Asynchronous macros play on the active layers and own the playback handler"
#    endif
void dynamic_macro_task(void);
void dynamic_macro_cancel(void);
#endif
