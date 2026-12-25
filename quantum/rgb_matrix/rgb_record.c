// Copyright 2024 yangzheng20003 (@yangzheng20003)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

/*
 * Custom per-key lighting: three slots of one colour per key, shown by the
 * PER_KEY_SLOT RGB matrix effect. While editing, every key press steps that
 * key through a fixed list of colours.
 */

#include "rgb_record.h"
#include "matrix.h"
#include "rgb_matrix.h"
#include "eeconfig.h"
#include "keycodes.h"
#include "util.h"
#include <string.h>

// Colours are stored as hue << 8 | saturation; brightness follows the matrix.
#define HS(h, s) ((uint16_t)(((h) << 8) | (s)))
#define HS_OFF 0x0000
#define HS_WHITE 0x0101
#define HS_RED HS(0, 255)
#define HS_YELLOW HS(43, 255)
#define HS_GREEN HS(85, 255)
#define HS_CYAN HS(106, 255)
#define HS_BLUE HS(170, 255)
#define HS_PURPLE HS(191, 255)

static const uint16_t colors[] = {HS_OFF, HS_RED, HS_GREEN, HS_BLUE, HS_YELLOW, HS_PURPLE, HS_CYAN, HS_WHITE};

// Store palette indices unless a board uses full hue/saturation presets.
#ifdef RGB_MATRIX_SLOT_HS
typedef uint16_t rgb_record_slot_t[MATRIX_ROWS][MATRIX_COLS];
#else
// The compact format follows the driver, so a render slice only visits
// its own LEDs and sparse matrices cost no extra storage.
typedef uint8_t rgb_record_slot_t[RGB_MATRIX_LED_COUNT];
#endif
STATIC_ASSERT(RGB_MATRIX_SLOT_INDEX_OFFSET < RGB_MATRIX_SLOT_DATA_OFFSET, "The slot selector must precede the colours");
STATIC_ASSERT(RGB_MATRIX_SLOT_DATA_OFFSET + RGB_RECORD_SLOTS * sizeof(rgb_record_slot_t) <= EECONFIG_KB_DATA_SIZE, "Reserve space for RGB Matrix slots in the keyboard datablock");

static rgb_record_slot_t slot_colors;
static uint8_t           current_slot;
static bool              editing;
static bool              layer_key_used;
static matrix_row_t      painted[MATRIX_ROWS];

__attribute__((weak)) void rgb_record_edit_finished_kb(void) {}

static uint32_t slot_offset(void) {
    return RGB_MATRIX_SLOT_DATA_OFFSET + current_slot * sizeof(slot_colors);
}

static void load_slot(void) {
    eeconfig_read_kb_datablock(slot_colors, slot_offset(), sizeof(slot_colors));
}

// A live EEPROM reset must discard the edit. Keep tracking swallowed
// presses until their releases arrive, even across a reset.
void rgb_record_init(void) {
    bool was_editing = editing;
    editing          = false;
    eeconfig_read_kb_datablock(&current_slot, RGB_MATRIX_SLOT_INDEX_OFFSET, 1);
    if (current_slot >= RGB_RECORD_SLOTS) current_slot = 0;
    load_slot();
    if (was_editing) rgb_record_edit_finished_kb();
}

void rgb_record_stop_edit(void) {
    if (!editing) return;
    editing = false;
    eeconfig_update_kb_datablock(slot_colors, slot_offset(), sizeof(slot_colors));
    rgb_record_edit_finished_kb();
}

void rgb_record_show(uint8_t slot) {
    if (slot >= RGB_RECORD_SLOTS) return;
    rgb_record_stop_edit();
    current_slot = slot;
    eeconfig_update_kb_datablock(&current_slot, RGB_MATRIX_SLOT_INDEX_OFFSET, 1);
    load_slot();
    if (rgb_matrix_get_mode() != RGB_MATRIX_PER_KEY_SLOT) rgb_matrix_mode(RGB_MATRIX_PER_KEY_SLOT);
}

static bool rgb_record_slot_visible(void) {
    return rgb_matrix_is_enabled() && rgb_matrix_get_val() && rgb_matrix_get_mode() == RGB_MATRIX_PER_KEY_SLOT;
}

void rgb_record_task(void) {
    // Includes changes made by the configurator while a slot was open.
    if (editing && !rgb_record_slot_visible()) rgb_record_stop_edit();
}

void rgb_record_toggle_edit(void) {
    if (editing) {
        rgb_record_stop_edit();
    } else if (rgb_record_slot_visible()) {
        layer_key_used = true;
        editing        = true;
    }
}

bool rgb_record_is_editing(void) {
    return editing;
}

void rgb_record_cycle_key(uint8_t row, uint8_t col) {
    if (row >= MATRIX_ROWS || col >= MATRIX_COLS) return;
#ifdef RGB_MATRIX_SLOT_HS
    uint16_t *color = &slot_colors[row][col];
    for (uint8_t i = 0; i < ARRAY_SIZE(colors); ++i) {
        if (colors[i] == *color) {
            *color = colors[(i + 1) % ARRAY_SIZE(colors)];
            return;
        }
    }
    *color = HS_OFF;
#else
    uint8_t led = g_led_config.matrix_co[row][col];
    if (led == NO_LED) return;
    uint8_t color = slot_colors[led];
    slot_colors[led] = color < ARRAY_SIZE(colors) - 1 ? color + 1 : 0;
#endif
}

static rgb_t slot_color_to_rgb(uint16_t color, uint8_t val) {
    switch (color) {
        case HS_OFF:
            return (rgb_t){0, 0, 0};
        case HS_WHITE:
            return hsv_to_rgb((hsv_t){0, 0, val});
        default:
            return hsv_to_rgb((hsv_t){color >> 8, color & 0xFF, val});
    }
}

void rgb_record_render(uint8_t led_min, uint8_t led_max) {
    uint8_t     val   = rgb_matrix_get_val();
    led_flags_t flags = rgb_matrix_get_flags();

#ifdef RGB_MATRIX_SLOT_HS
    for (uint8_t row = 0; row < MATRIX_ROWS; row++) {
        for (uint8_t col = 0; col < MATRIX_COLS; col++) {
            uint8_t led = g_led_config.matrix_co[row][col];
            if (led == NO_LED || led < led_min || led >= led_max || !HAS_ANY_FLAGS(g_led_config.flags[led], flags)) continue;
            rgb_t rgb = slot_color_to_rgb(slot_colors[row][col], val);
            rgb_matrix_set_color(led, rgb.r, rgb.g, rgb.b);
        }
    }
#else
    for (uint8_t led = led_min; led < led_max; ++led) {
        uint8_t color = slot_colors[led];
        if (!color || color >= ARRAY_SIZE(colors) || !HAS_ANY_FLAGS(g_led_config.flags[led], flags)) continue;
        rgb_t rgb = slot_color_to_rgb(colors[color], val);
        rgb_matrix_set_color(led, rgb.r, rgb.g, rgb.b);
    }
#endif
}

// Existing dynamic maps may contain the board's previous four keycodes.
static uint16_t slot_keycode(uint16_t keycode) {
#ifdef RGB_MATRIX_SLOT_LEGACY_FIRST
    if (keycode >= RGB_MATRIX_SLOT_LEGACY_FIRST && keycode < RGB_MATRIX_SLOT_LEGACY_FIRST + 4)
        return RM_SLT1 + (keycode - RGB_MATRIX_SLOT_LEGACY_FIRST);
#endif
    return keycode;
}

// Paint physical positions before combos replace them with a synthetic
// event. Only consume releases for presses the editor took, even if editing
// starts or stops while a key is held.
bool rgb_record_pre_process(uint16_t keycode, keyrecord_t *record) {
    // A settings change can precede the next render pass.
    rgb_record_task();
    keyevent_t event = record->event;
    uint8_t    row   = event.key.row;
    uint8_t    col   = event.key.col;
    if (!IS_KEYEVENT(event) || row >= MATRIX_ROWS || col >= MATRIX_COLS) return !rgb_record_is_editing();

    matrix_row_t bit         = (matrix_row_t)1 << col;
    bool         was_painted = painted[row] & bit;
    painted[row] &= ~bit;
    if (!event.pressed && was_painted) return false;
    if (!rgb_record_is_editing()) return true;

    if (IS_QK_MOMENTARY(keycode)) {
        // Fn on its own colours the Fn key.
        if (event.pressed) {
            layer_key_used = false;
        } else if (!layer_key_used) {
            rgb_record_cycle_key(row, col);
        }
        return true;
    }

    if (!event.pressed) return true;
    layer_key_used = true;
    keycode = slot_keycode(keycode);
    if ((keycode >= RM_SLT1 && keycode <= RM_CLR) || keycode == RM_NEXT || keycode == RM_PREV) return true;

    painted[row] |= bit;
    rgb_record_cycle_key(row, col);
    return false;
}

bool rgb_record_process(uint16_t keycode, keyrecord_t *record) {
    keycode = slot_keycode(keycode);
    if (keycode < RM_SLT1 || keycode > RM_CLR) return true;
    if (record->event.pressed) {
        if (keycode == RM_EDIT) {
            rgb_record_toggle_edit();
        } else if (keycode == RM_CLR) {
            if (editing) memset(slot_colors, 0, sizeof(slot_colors));
        } else {
            rgb_record_show(keycode - RM_SLT1);
        }
    }
    return false;
}
