// SPDX-License-Identifier: GPL-2.0-or-later
#include "quantum.h"

static const key_override_t ctrl_a = ko_make_basic(MOD_BIT(KC_LCTL), KC_A, LSFT(KC_LCTL));
static const key_override_t ctrl_b = ko_make_basic(MOD_BIT(KC_LCTL), KC_B, KC_D);

static bool clear_during_callback(bool activated, void *context) {
    clear_keyboard();
    return true;
}

static const key_override_t ctrl_c = {
    .trigger_mods  = MOD_BIT(KC_LCTL),
    .trigger       = KC_C,
    .replacement   = KC_LSFT,
    .options       = ko_options_default,
    .layers        = ~0,
    .custom_action = clear_during_callback,
};
const key_override_t *key_overrides[] = {&ctrl_a, &ctrl_b, &ctrl_c};
