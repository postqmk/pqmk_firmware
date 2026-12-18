// SPDX-License-Identifier: GPL-2.0-or-later
#include QMK_KEYBOARD_H
#include "ducky_dip.h"

enum layers { BASE, FROW, FN, NUMBERS, MOUSE_KEYS, SYSTEM_KEYS };
enum custom_keycodes { ROW_TOG = QK_KB_0 };

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    if (keycode != ROW_TOG) return true;
    // DIP 1 enables the shortcut. Start with digits on every power-up.
    if (!(ducky_dips() & 1)) return false;
    if (record->event.pressed) layer_invert(FROW);
    return false;
}

layer_state_t layer_state_set_user(layer_state_t state) {
    // Releasing Fn before Alt or Shift also exits the nested layer.
    if (!(state & (1u << FN))) state &= ~((1u << MOUSE_KEYS) | (1u << SYSTEM_KEYS));
    return update_tri_layer_state(state, FROW, FN, NUMBERS);
}

// clang-format off
// F-row lock swaps only the twelve number-row keys. Keep the rest of Fn usable.
#define F_KEYS KC_F1, KC_F2, KC_F3, KC_F4, KC_F5, KC_F6, KC_F7, KC_F8, KC_F9, KC_F10, KC_F11, KC_F12
#define DIGITS KC_1, KC_2, KC_3, KC_4, KC_5, KC_6, KC_7, KC_8, KC_9, KC_0, KC_MINS, KC_EQL
#define ROW_LAYER(keys) LAYOUT( \
    _______, keys, _______, _______, \
    _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, \
    _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, \
    _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, \
    _______, _______, _______, _______, _______, _______, _______, _______, _______, _______ \
)

const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
    [BASE] = LAYOUT(
        KC_ESC,  KC_1,    KC_2,    KC_3,    KC_4,    KC_5,    KC_6,    KC_7,    KC_8,    KC_9,    KC_0,    KC_MINS, KC_EQL,  KC_BSPC, KC_DEL,
        KC_TAB,  KC_Q,    KC_W,    KC_E,    KC_R,    KC_T,    KC_Y,    KC_U,    KC_I,    KC_O,    KC_P,    KC_LBRC, KC_RBRC, KC_BSLS, KC_PGUP,
        KC_CAPS, KC_A,    KC_S,    KC_D,    KC_F,    KC_G,    KC_H,    KC_J,    KC_K,    KC_L,    KC_SCLN, KC_QUOT,          KC_ENT,  KC_PGDN,
        KC_LSFT,          KC_Z,    KC_X,    KC_C,    KC_V,    KC_B,    KC_N,    KC_M,    KC_COMM, KC_DOT,  KC_SLSH,          KC_RSFT, KC_UP,
        KC_LCTL, KC_LGUI, KC_LALT,                            KC_SPC,                     KC_RALT, MO(FN), KC_RCTL, KC_LEFT, KC_DOWN, KC_RGHT
    ),
    [FROW] = ROW_LAYER(F_KEYS),
    [NUMBERS] = ROW_LAYER(DIGITS),
    [FN] = LAYOUT(
        KC_GRV,  KC_F1,   KC_F2,   KC_F3,   KC_F4,   KC_F5,   KC_F6,   KC_F7,   KC_F8,   KC_F9,   KC_F10,  KC_F11,  KC_F12,  KC_DEL,  XXXXXXX,
        KC_CAPS, KC_MPRV, KC_MPLY, KC_MNXT, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, KC_INS,  KC_PAUS, KC_PGUP, KC_HOME, KC_PSCR, ROW_TOG, XXXXXXX,
        XXXXXXX, KC_MUTE, KC_VOLD, KC_VOLU, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, KC_SCRL, KC_UP,   KC_PGDN, KC_END,           XXXXXXX, XXXXXXX,
        _______,          XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, KC_CALC, XXXXXXX, KC_LEFT, KC_DOWN, KC_RGHT,          MO(SYSTEM_KEYS), XXXXXXX,
        XXXXXXX, _______, MO(MOUSE_KEYS),                     XXXXXXX,             MO(MOUSE_KEYS), _______, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX
    ),
    [MOUSE_KEYS] = LAYOUT(
        XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX,
        XXXXXXX, MS_BTN1, MS_UP,   MS_BTN2, MS_WHLU, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX,
        XXXXXXX, MS_LEFT, MS_DOWN, MS_RGHT, MS_WHLD, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX,          XXXXXXX, XXXXXXX,
        XXXXXXX,          XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX,
        XXXXXXX, GU_TOGG, XXXXXXX,                            XXXXXXX,                XXXXXXX, _______, XXXXXXX, XXXXXXX, GU_TOGG, XXXXXXX
    ),
    [SYSTEM_KEYS] = LAYOUT(
        QK_BOOT, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______
    ),
};
// clang-format on
