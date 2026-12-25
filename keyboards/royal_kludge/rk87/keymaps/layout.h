// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#define FN_ESC QK_BOOT
#define FN_WIN GU_TOGG
#define FN_BSPC QK_CLEAR_EEPROM

#ifdef RK87_PWM
#    define LIGHT_KEY(kc) kc
#    define FN_ARROW(rgb, nav) rgb
#else
#    define LIGHT_KEY(kc) KC_TRNS
#    define FN_ARROW(rgb, nav) nav
#endif

#ifdef DYNAMIC_MACRO_ENABLE
#    define MACRO_KEY(kc) kc
#else
#    define MACRO_KEY(kc) KC_TRNS
#endif

#ifdef MOUSEKEY_ENABLE
#    define MOUSE_KEY(kc) kc
#else
#    define MOUSE_KEY(kc) KC_TRNS
#endif

#ifdef WIRELESS_DRIVER_BK3632
#    define HOST_KEY(kc) kc
#else
#    define HOST_KEY(kc) KC_TRNS
#endif

#ifdef RGB_MATRIX_SLOT_ENABLE
#    define SLOT_KEY(kc) kc
#else
#    define SLOT_KEY(kc) KC_TRNS
#endif

// Only the function row differs. Keep the two boards' printed media order
// on Mac as well as Windows, with the Mac shortcuts on F1 through F4.
#ifdef KEYBOARD_royal_kludge_rk87_sink87g_rgb
#    define WIN_F4 KC_MSEL
#    define MEDIA_ROW KC_MPRV, KC_MNXT, KC_MPLY, KC_MSTP, KC_VOLU, KC_VOLD, KC_MUTE, KC_CALC
#else
#    define WIN_F4 KC_CALC
#    define MEDIA_ROW KC_MSEL, KC_MSTP, KC_MPRV, KC_MPLY, KC_MNXT, KC_MUTE, KC_VOLD, KC_VOLU
#endif

// Expand MEDIA_ROW before LAYOUT_tkl_ansi counts its arguments.
#define FN_LAYER(...) LAYOUT_tkl_ansi(__VA_ARGS__)
#define RK87_FN(f1, f2, f3, f4) FN_LAYER( \
    FN_ESC,  f1, f2, f3, f4, MEDIA_ROW, SLOT_KEY(RM_EDIT), LIGHT_KEY(RM_NEXT), LIGHT_KEY(RM_HUEU), \
    _______, SLOT_KEY(RM_SLT1), SLOT_KEY(RM_SLT2), SLOT_KEY(RM_SLT3), _______, _______, _______, _______, _______, _______, LIGHT_KEY(RM_TOGG), _______, _______, FN_BSPC, QK_REBOOT, LIGHT_KEY(RM_NEXT), LIGHT_KEY(RM_HUEU), \
    _______, HOST_KEY(RADIO_BT1), HOST_KEY(RADIO_BT2), HOST_KEY(RADIO_BT3), HOST_KEY(OU_2P4G), HOST_KEY(OU_USB), MOUSE_KEY(MS_WHLU), MOUSE_KEY(MS_BTN1), MOUSE_KEY(MS_UP), MOUSE_KEY(MS_BTN2), HOST_KEY(RADIO_PAIR), _______, _______, _______, SLOT_KEY(RM_CLR), LIGHT_KEY(RM_PREV), LIGHT_KEY(RM_HUED), \
    _______, PDF(0), PDF(2), _______, _______, _______, MOUSE_KEY(MS_WHLD), MOUSE_KEY(MS_LEFT), MOUSE_KEY(MS_DOWN), MOUSE_KEY(MS_RGHT), _______, _______, _______, \
    _______, MACRO_KEY(DM_REC1), MACRO_KEY(DM_REC2), MACRO_KEY(DM_RSTP), MACRO_KEY(DM_PLY1), LIGHT_KEY(SHOW_BATTERY), MACRO_KEY(DM_PLY2), _______, _______, _______, _______, _______, FN_ARROW(RM_VALU, KC_PGUP), \
    _______, FN_WIN,  _______, _______, _______, _______, _______, _______, FN_ARROW(RM_SPDD, KC_HOME), FN_ARROW(RM_VALD, KC_PGDN), FN_ARROW(RM_SPDU, KC_END) \
)

const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
    [0] = LAYOUT_tkl_ansi(
        KC_ESC, KC_F1, KC_F2, KC_F3, KC_F4, KC_F5, KC_F6, KC_F7, KC_F8, KC_F9, KC_F10, KC_F11, KC_F12, KC_PSCR, KC_SCRL, KC_PAUS,
        KC_GRV, KC_1, KC_2, KC_3, KC_4, KC_5, KC_6, KC_7, KC_8, KC_9, KC_0, KC_MINS, KC_EQL, KC_BSPC, KC_INS, KC_HOME, KC_PGUP,
        KC_TAB, KC_Q, KC_W, KC_E, KC_R, KC_T, KC_Y, KC_U, KC_I, KC_O, KC_P, KC_LBRC, KC_RBRC, KC_BSLS, KC_DEL, KC_END, KC_PGDN,
        KC_CAPS, KC_A, KC_S, KC_D, KC_F, KC_G, KC_H, KC_J, KC_K, KC_L, KC_SCLN, KC_QUOT, KC_ENT,
        KC_LSFT, KC_Z, KC_X, KC_C, KC_V, KC_B, KC_N, KC_M, KC_COMM, KC_DOT, KC_SLSH, KC_RSFT, KC_UP,
        KC_LCTL, KC_LGUI, KC_LALT, KC_SPC, KC_RALT, MO(1), KC_APP, KC_RCTL, KC_LEFT, KC_DOWN, KC_RGHT
    ),
    [1] = RK87_FN(KC_MYCM, KC_WHOM, KC_MAIL, WIN_F4),
    [2] = LAYOUT_tkl_ansi(
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, KC_LOPT, KC_LCMD, _______, KC_RCMD, MO(3), _______, _______, _______, _______, _______
    ),
    [3] = RK87_FN(KC_BRID, KC_BRIU, LCTL(KC_UP), LGUI(KC_D)),
};
