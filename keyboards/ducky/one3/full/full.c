// Copyright 2026 doombadroid (@doombadroid)
// SPDX-License-Identifier: GPL-2.0-or-later
// PQMK modified 2026-12-18: use the shared startup DIP sample.
#include QMK_KEYBOARD_H
#include "ducky_dip.h"

bool process_record_kb(uint16_t keycode, keyrecord_t *record) {
    if (!process_record_user(keycode, record)) return false;
    // DIP 1 prevents locking the GUI keys. Allow unlocking an existing lock.
    if ((ducky_dips() & 1) && (keycode == GU_OFF || (keycode == GU_TOGG && !keymap_config.no_gui))) return false;
    if ((ducky_dips() & 8) && keycode == KC_RGUI) {
        if (record->event.pressed)
            register_code(KC_APP);
        else
            unregister_code(KC_APP);
        return false;
    }
    return true;
}
