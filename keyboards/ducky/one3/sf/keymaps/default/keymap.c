// SPDX-License-Identifier: GPL-2.0-or-later
#include QMK_KEYBOARD_H
#include "ducky_dip.h"
#include "flash_layout.h"
#include "rgb.h"

enum layers { BASE, FROW, FN, NUMBERS, MOUSE_KEYS, SYSTEM_KEYS };
enum custom_keycodes { ROW_TOG = QK_KB_0, FX_MODE, MIX_R, MIX_G, MIX_B, MIX_CLR, FX_HUE };

#ifdef RGB_MATRIX_ENABLE
#    define LIGHT(k) k
#    define FULL_EFFECTS (1u << 13)
static uint8_t  levels[3];
static bool     mixing;
#    ifdef PQP_ENABLE
static uint8_t mix_previews;
#    endif
static uint32_t mode_start;

void keyboard_post_init_user(void) {
    uint32_t state = eeconfig_read_kb();
    for (unsigned i = 0; i < 3; ++i) {
        uint8_t level = (state >> (4 * i)) & 15;
        levels[i]     = level <= 10 ? level : 0;
    }
    mixing = (state & (1u << 12)) != 0;

    // Through 0068 the only modes after solid were breathing, horizontal
    // cycle, reactive simple and (optionally) SuperLumi. Translate even if
    // lighting is off. The next normal journal save records both changes.
    if (!(state & FULL_EFFECTS)) {
        switch (rgb_matrix_config.mode) {
            case 2: rgb_matrix_config.mode = RGB_MATRIX_BREATHING; break;
            case 3: rgb_matrix_config.mode = RGB_MATRIX_CYCLE_LEFT_RIGHT; break;
            case 4: rgb_matrix_config.mode = RGB_MATRIX_SOLID_REACTIVE_SIMPLE; break;
#    ifdef SUPERLUMI_ENABLE
            case 5: rgb_matrix_config.mode = RGB_MATRIX_SCRIPT; break;
#    endif
            default: rgb_matrix_config.mode = RGB_MATRIX_SOLID_COLOR; break;
        }
        eeconfig_force_flush_rgb_matrix();
        eeconfig_update_kb(state | FULL_EFFECTS);
    }
}

static void save_mix(void) {
#    ifdef PQP_ENABLE
    mix_previews = 0;
#    endif
    eeconfig_update_kb(FULL_EFFECTS | levels[0] | (levels[1] << 4) | (levels[2] << 8) | (mixing << 12));
}

static void save_lighting(void) {
    eeconfig_force_flush_rgb_matrix();
    save_mix();
}

#    ifdef PQP_ENABLE
#        include "pqp/pqp.h"
// A settings reset can be followed by a script save before the next boot.
// Mark the new effect table immediately so that save is never migrated.
void eeconfig_init_kb(void) {
    levels[0] = levels[1] = levels[2] = 0;
    mixing = false;
    save_mix();
    eeconfig_init_user();
}

void pqp_light_changed(uint8_t field, pqp_light_action_t action) {
    // Effect (1) and colour (4) can independently mask the manual mix.
    // Turning the lights off alone preserves it. A colour save, even
    // while dark, replaces it on the next physical toggle.
    if (field != 1 && field != 4) return;
    uint8_t mask = 1u << field;
    if (action == PQP_LIGHT_REVERT || (field == 1 && !rgb_matrix_is_enabled())) {
        mix_previews &= ~mask;
        if (!mix_previews) mixing = (eeconfig_read_kb() & (1u << 12)) != 0;
    } else {
        mixing = false;
        if (action == PQP_LIGHT_SAVE)
            save_mix();
        else
            mix_previews |= mask;
    }
}
#    elif defined(VIA_ENABLE)
#        include "via.h"
// VIA enables lighting when selecting an effect, but the core ignores
// color changes while off. Only clear the mix for changes that take effect.
bool via_command_kb(uint8_t *data, uint8_t length) {
    if (length < 4 || data[1] != id_qmk_rgb_matrix_channel) return false;
    if (data[0] == id_custom_set_value) {
        bool select_effect = data[2] == id_qmk_rgb_matrix_effect && data[3] != 0;
        bool set_color     = data[2] == id_qmk_rgb_matrix_color && rgb_matrix_is_enabled();
        if (select_effect || set_color) mixing = false;
    } else if (data[0] == id_custom_save) {
        save_mix();
    }
    return false;
}
#    endif

bool rgb_matrix_indicators_user(void) {
    if (mixing && rgb_matrix_is_enabled() && rgb_matrix_get_mode() == RGB_MATRIX_SOLID_COLOR) {
        uint8_t v = rgb_matrix_get_val();
        rgb_matrix_set_color_all(levels[0] * v / 10, levels[1] * v / 10, levels[2] * v / 10);
    }
    led_t host = host_keyboard_led_state();
    if (host.caps_lock) ducky_rgb_indicator(g_led_config.matrix_co[3][0], 255, 255, 255);
    if (host.scroll_lock) ducky_rgb_indicator(g_led_config.matrix_co[3][8], 255, 0, 192);
    if (keymap_config.no_gui) ducky_rgb_indicator(g_led_config.matrix_co[0][1], 255, 0, 0);
    if (layer_state_is(FROW)) {
        // Both positions work before a physical layout has been selected.
        uint8_t ansi = g_led_config.matrix_co[2][13], iso = g_led_config.matrix_co[3][12];
        if (g_led_config.flags[ansi]) ducky_rgb_indicator(ansi, 255, 80, 0);
        if (g_led_config.flags[iso]) ducky_rgb_indicator(iso, 255, 80, 0);
    }
    if (ducky_partition_failed()) ducky_rgb_indicator(g_led_config.matrix_co[1][0], 255, 0, 0);
    return true;
}
#else
#    define LIGHT(k) KC_NO
#endif

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
#ifdef RGB_MATRIX_ENABLE
    // Let core apply the color change, including Shift reversal. Brightness
    // and speed adjustments should keep the manual mix.
#    ifdef RGB_TRIGGER_ON_KEYDOWN
    bool color_event = record->event.pressed;
#    else
    bool color_event = !record->event.pressed;
#    endif
    if (mixing && color_event && keycode >= RM_HUEU && keycode <= RM_SATD && rgb_matrix_is_enabled()) {
        mixing = false;
        save_mix();
    }
    if (keycode == FX_MODE) {
        if (record->event.pressed)
            mode_start = timer_read32();
        else if (timer_elapsed32(mode_start) >= 3000)
            rgb_matrix_disable_noeeprom();
        else if (!rgb_matrix_is_enabled())
            rgb_matrix_enable_noeeprom();
        else {
            mixing = false;
            rgb_matrix_step_noeeprom();
        }
        if (!record->event.pressed) save_lighting();
        return false;
    }
    if (keycode >= MIX_R && keycode <= FX_HUE) {
        if (!record->event.pressed) return false;
        rgb_matrix_enable_noeeprom();
        rgb_matrix_mode_noeeprom(RGB_MATRIX_SOLID_COLOR);
        mixing = keycode != FX_HUE;
        if (keycode == FX_HUE)
            rgb_matrix_increase_hue_noeeprom();
        else if (keycode == MIX_CLR)
            levels[0] = levels[1] = levels[2] = 0;
        else {
            uint8_t *level = &levels[keycode - MIX_R];
            *level         = *level == 10 ? 0 : *level + 1;
        }
        save_lighting();
        return false;
    }
#endif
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
#define ROW_LAYER(keys) LAYOUT_all( \
    _______, keys, _______, _______, \
    _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, \
    _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, \
    _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, \
    _______, _______, _______, _______, _______, _______, _______, _______, _______, _______ \
)

const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
    [BASE] = LAYOUT_all(
        KC_ESC,  KC_1,    KC_2,    KC_3,    KC_4,    KC_5,    KC_6,    KC_7,    KC_8,    KC_9,    KC_0,    KC_MINS, KC_EQL,  KC_BSPC, KC_DEL,
        KC_TAB,  KC_Q,    KC_W,    KC_E,    KC_R,    KC_T,    KC_Y,    KC_U,    KC_I,    KC_O,    KC_P,    KC_LBRC, KC_RBRC, KC_BSLS, KC_PGUP,
        KC_CAPS, KC_A,    KC_S,    KC_D,    KC_F,    KC_G,    KC_H,    KC_J,    KC_K,    KC_L,    KC_SCLN, KC_QUOT, KC_NUHS, KC_ENT,  KC_PGDN,
        KC_LSFT, KC_NUBS, KC_Z,    KC_X,    KC_C,    KC_V,    KC_B,    KC_N,    KC_M,    KC_COMM, KC_DOT,  KC_SLSH,          KC_RSFT, KC_UP,
        KC_LCTL, KC_LGUI, KC_LALT,                            KC_SPC,                     KC_RALT, MO(FN), KC_RCTL, KC_LEFT, KC_DOWN, KC_RGHT
    ),
    [FROW] = ROW_LAYER(F_KEYS),
    [NUMBERS] = ROW_LAYER(DIGITS),
    [FN] = LAYOUT_all(
        KC_GRV,  KC_F1,   KC_F2,   KC_F3,   KC_F4,   KC_F5,   KC_F6,   KC_F7,   KC_F8,   KC_F9,   KC_F10,  KC_F11,  KC_F12,  KC_DEL,  XXXXXXX,
        KC_CAPS, KC_MPRV, KC_MPLY, KC_MNXT, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, KC_INS,  KC_PAUS, KC_PGUP, KC_HOME, KC_PSCR, ROW_TOG, XXXXXXX,
        XXXXXXX, KC_MUTE, KC_VOLD, KC_VOLU, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, KC_SCRL, KC_UP,   KC_PGDN, KC_END, ROW_TOG, XXXXXXX, XXXXXXX,
        _______, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, KC_CALC, XXXXXXX, KC_LEFT, KC_DOWN, KC_RGHT,          MO(SYSTEM_KEYS), XXXXXXX,
        XXXXXXX, _______, MO(MOUSE_KEYS),                     XXXXXXX,             MO(MOUSE_KEYS), _______, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX
    ),
    [MOUSE_KEYS] = LAYOUT_all(
        XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX,
        XXXXXXX, MS_BTN1, MS_UP,   MS_BTN2, MS_WHLU, LIGHT(FX_MODE), XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX,
        XXXXXXX, MS_LEFT, MS_DOWN, MS_RGHT, MS_WHLD, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX, XXXXXXX,
        XXXXXXX, XXXXXXX, LIGHT(MIX_R), LIGHT(MIX_G), LIGHT(MIX_B), LIGHT(MIX_CLR), XXXXXXX, XXXXXXX, XXXXXXX, LIGHT(RM_SPDD), XXXXXXX, LIGHT(RM_SPDU), XXXXXXX, LIGHT(RM_TOGG),
        XXXXXXX, GU_TOGG, XXXXXXX,                            LIGHT(FX_HUE),                XXXXXXX, _______, XXXXXXX, LIGHT(RM_VALD), GU_TOGG, LIGHT(RM_VALU)
    ),
    [SYSTEM_KEYS] = LAYOUT_all(
        QK_BOOT, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______
    ),
};
// clang-format on
