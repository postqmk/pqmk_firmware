// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Include once from the selected keymap. These arrays are the ordinary QMK
// introspection targets. The active prefix of each array is set after consent.
#include "pqp.h"
combo_t                 key_combos[4];
tap_dance_action_t      tap_dance_actions[4];
static key_override_t   overrides[4];
const key_override_t   *key_overrides[] = {&overrides[0], &overrides[1], &overrides[2], &overrides[3]};
static uint16_t         chords[4][3];
static tap_dance_pair_t pairs[4];

void pqp_bind(uint8_t kind, uint8_t index, uint16_t a, uint16_t b, uint16_t c) {
    switch (kind) {
        case 0:
            pairs[index]             = (tap_dance_pair_t){a, b};
            tap_dance_actions[index] = (tap_dance_action_t){.fn = {tap_dance_pair_on_each_tap, tap_dance_pair_finished, tap_dance_pair_reset, NULL}, .user_data = &pairs[index]};
            break;
        case 1:
            chords[index][0]  = a;
            chords[index][1]  = b;
            key_combos[index] = (combo_t)COMBO(chords[index], c);
            break;
        case 2:
            overrides[index] = ko_make_basic(b, a, c);
            break;
    }
}
