// Copyright 2024 SDK (@sdk66)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#include QMK_KEYBOARD_H

enum layers {
    WIN_BASE,
    WIN_FN,
    MAC_BASE, // the keyboard code expects macOS on layer 2
    MAC_FN,
    SYSTEM,
};

// clang-format off
const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
    [WIN_BASE] = LAYOUT(
        KC_ESC,   KC_F1,    KC_F2,    KC_F3,    KC_F4,    KC_F5,    KC_F6,    KC_F7,    KC_F8,    KC_F9,    KC_F10,   KC_F11,   KC_F12,   KC_CALC,  KC_PSCR,  KC_SCRL,  KC_PAUS,
        KC_GRV,   KC_1,     KC_2,     KC_3,     KC_4,     KC_5,     KC_6,     KC_7,     KC_8,     KC_9,     KC_0,     KC_MINS,  KC_EQL,   KC_BSPC,  KC_INS,   KC_HOME,  KC_PGUP,
        KC_TAB,   KC_Q,     KC_W,     KC_E,     KC_R,     KC_T,     KC_Y,     KC_U,     KC_I,     KC_O,     KC_P,     KC_LBRC,  KC_RBRC,  KC_BSLS,  KC_DEL,   KC_END,   KC_PGDN,
        KC_CAPS,  KC_A,     KC_S,     KC_D,     KC_F,     KC_G,     KC_H,     KC_J,     KC_K,     KC_L,     KC_SCLN,  KC_QUOT,            KC_ENT,   KC_MUTE,
        KC_LSFT,  KC_Z,     KC_X,     KC_C,     KC_V,     KC_B,     KC_N,     KC_M,     KC_COMM,  KC_DOT,   KC_SLSH,  KC_RSFT,                                KC_UP,
        KC_LCTL,  KC_LGUI,  KC_LALT,                      KC_SPC,                       KC_RALT,  MO(WIN_FN), KC_APP, KC_RCTL,                      KC_LEFT,  KC_DOWN,  KC_RGHT
    ),
    [WIN_FN] = LAYOUT(
        _______,  KC_MYCM,  KC_WHOM,  KC_MAIL,  KC_CALC,  KC_MSEL,  KC_MSTP,  KC_MPRV,  KC_MPLY,  KC_MNXT,  KC_MUTE,  KC_VOLD,  KC_VOLU,  _______,  RM_EDIT,  RM_NEXT,  _______,
        _______,  RM_SLT1,  RM_SLT2,  RM_SLT3,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  RM_TOGG,  SL_NEXT, RM_HUEU,  _______,
        _______,  BT_PRF1,  BT_PRF2,  BT_PRF3,  RM_CLR,   _______,  _______,  _______,  _______,  _______,  P2P4G,    _______,  _______,  _______,  _______,  _______,  _______,
        _______,  PDF(WIN_BASE), PDF(MAC_BASE), _______, _______, _______, _______, _______, _______, _______, _______, _______,  BAT_LVL,  _______,
        _______,  _______,  _______,  _______,  _______,  NK_TOGG,  _______,  _______,  _______,  _______,  _______,  MO(SYSTEM),                             RM_VALU,
        _______,  GU_TOGG,  _______,                      EE_CLR,                       _______,  _______,  _______,  _______,                      RM_SPDD,  RM_VALD,  RM_SPDU
    ),
    [MAC_BASE] = LAYOUT(
        KC_ESC,   KC_F1,    KC_F2,    KC_F3,    KC_F4,    KC_F5,    KC_F6,    KC_F7,    KC_F8,    KC_F9,    KC_F10,   KC_F11,   KC_F12,   KC_CALC,  KC_PSCR,  KC_SCRL,  KC_PAUS,
        KC_GRV,   KC_1,     KC_2,     KC_3,     KC_4,     KC_5,     KC_6,     KC_7,     KC_8,     KC_9,     KC_0,     KC_MINS,  KC_EQL,   KC_BSPC,  KC_INS,   KC_HOME,  KC_PGUP,
        KC_TAB,   KC_Q,     KC_W,     KC_E,     KC_R,     KC_T,     KC_Y,     KC_U,     KC_I,     KC_O,     KC_P,     KC_LBRC,  KC_RBRC,  KC_BSLS,  KC_DEL,   KC_END,   KC_PGDN,
        KC_CAPS,  KC_A,     KC_S,     KC_D,     KC_F,     KC_G,     KC_H,     KC_J,     KC_K,     KC_L,     KC_SCLN,  KC_QUOT,            KC_ENT,   KC_MUTE,
        KC_LSFT,  KC_Z,     KC_X,     KC_C,     KC_V,     KC_B,     KC_N,     KC_M,     KC_COMM,  KC_DOT,   KC_SLSH,  KC_RSFT,                                KC_UP,
        KC_LCTL,  KC_LALT,  KC_LGUI,                      KC_SPC,                       KC_RGUI,  MO(MAC_FN), KC_APP, KC_RCTL,                      KC_LEFT,  KC_DOWN,  KC_RGHT
    ),
    [MAC_FN] = LAYOUT(
        _______,  KC_BRID,  KC_BRIU,  _______,  _______,  RM_VALD,  RM_VALU,  KC_MPRV,  KC_MPLY,  KC_MNXT,  KC_MUTE,  KC_VOLD,  KC_VOLU,  _______,  RM_EDIT,  RM_NEXT,  _______,
        _______,  RM_SLT1,  RM_SLT2,  RM_SLT3,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  RM_TOGG,  SL_NEXT, RM_HUEU,  _______,
        _______,  BT_PRF1,  BT_PRF2,  BT_PRF3,  RM_CLR,   _______,  _______,  _______,  _______,  _______,  P2P4G,    _______,  _______,  _______,  _______,  _______,  _______,
        _______,  PDF(WIN_BASE), PDF(MAC_BASE), _______, _______, _______, _______, _______, _______, _______, _______, _______,  BAT_LVL,  _______,
        _______,  _______,  _______,  _______,  _______,  NK_TOGG,  _______,  _______,  _______,  _______,  _______,  MO(SYSTEM),                             RM_VALU,
        _______,  _______,  _______,                      EE_CLR,                       _______,  _______,  _______,  _______,                      RM_SPDD,  RM_VALD,  RM_SPDU
    ),
    [SYSTEM] = LAYOUT(
        QK_BOOT,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,
        _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,
        _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,
        _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,            _______,  _______,
        _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,  _______,                                _______,
        _______,  _______,  _______,                      _______,                      _______,  _______,  _______,  _______,                      _______,  _______,  _______
    ),
};

const uint16_t PROGMEM encoder_map[][NUM_ENCODERS][NUM_DIRECTIONS] = {
    [WIN_BASE] = {ENCODER_CCW_CW(KC_VOLD, KC_VOLU)},
    [WIN_FN]   = {ENCODER_CCW_CW(_______, _______)},
    [MAC_BASE] = {ENCODER_CCW_CW(KC_VOLD, KC_VOLU)},
    [MAC_FN]   = {ENCODER_CCW_CW(_______, _______)},
    [SYSTEM]   = {ENCODER_CCW_CW(_______, _______)},
};
// clang-format on

#ifdef PQP_ENABLE
#    include "pqp/dynamic.h"
#endif
