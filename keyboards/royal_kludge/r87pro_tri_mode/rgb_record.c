// Copyright 2024 yangzheng20003 (@yangzheng20003)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

/*
 * Custom per-key lighting: three slots of one colour per key, shown by the
 * PER_KEY_SLOT RGB matrix effect. While editing, every key press steps that
 * key through a fixed list of colours.
 */

#include QMK_KEYBOARD_H
#include "rgb_record.h"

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
#define ________ HS_OFF

typedef uint16_t rgb_record_slot_t[MATRIX_ROWS][MATRIX_COLS];

static const uint16_t colors[] = {HS_OFF, HS_RED, HS_GREEN, HS_BLUE, HS_YELLOW, HS_PURPLE, HS_CYAN, HS_WHITE};

// clang-format off
static const rgb_record_slot_t default_slots[RGB_RECORD_SLOTS] = {
    [0] = LAYOUT(
        HS_GREEN, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________,
        ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________,
        ________, ________, HS_GREEN, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________,
        ________, HS_GREEN, HS_GREEN, HS_GREEN, ________, ________, ________, ________, ________, ________, ________, ________,           ________, ________,
        ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________,                               HS_GREEN,
        ________, ________, ________,                     ________,                     ________, ________, ________, ________,                     HS_GREEN, HS_GREEN, HS_GREEN
    ),
    [1] = LAYOUT(
        ________, HS_RED,   HS_RED,   HS_RED,   ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________,
        ________, HS_RED,   HS_RED,   HS_RED,   HS_RED,   HS_RED,   ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________,
        HS_RED,   HS_RED,   HS_RED,   HS_RED,   HS_RED,   ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________,
        ________, HS_RED,   HS_RED,   HS_RED,   ________, HS_RED,   ________, ________, ________, ________, ________, ________,           ________, ________,
        HS_RED,   ________, ________, ________, ________, HS_RED,   ________, ________, ________, ________, ________, ________,                               ________,
        HS_RED,   ________, HS_RED,                       ________,                     ________, ________, ________, ________,                     ________, ________, ________
    ),
    [2] = LAYOUT(
        HS_BLUE,  ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________,
        ________, HS_BLUE,  HS_BLUE,  HS_BLUE,  HS_BLUE,  HS_BLUE,  HS_BLUE,  HS_BLUE,  ________, ________, ________, ________, ________, ________, ________, ________, ________,
        ________, HS_BLUE,  HS_BLUE,  HS_BLUE,  HS_BLUE,  HS_BLUE,  ________, ________, ________, ________, ________, ________, ________, ________, ________, ________, ________,
        ________, HS_BLUE,  HS_BLUE,  HS_BLUE,  HS_BLUE,  HS_BLUE,  ________, ________, ________, ________, ________, ________,           ________, ________,
        ________, ________, ________, HS_BLUE,  HS_BLUE,  ________, ________, ________, ________, ________, ________, ________,                               ________,
        ________, ________, ________,                     ________,                     ________, ________, ________, ________,                     ________, ________, ________
    ),
};
// clang-format on

static rgb_record_slot_t slot_colors;
static uint8_t           current_slot = 0;
static bool              editing      = false;

static uint32_t slot_offset(uint8_t slot) {
    return RGB_RECORD_OFFSET + slot * sizeof(rgb_record_slot_t);
}

static void load_slot(uint8_t slot) {
    eeconfig_read_kb_datablock(slot_colors, slot_offset(slot), sizeof(slot_colors));
}

static void save_slot(uint8_t slot) {
    eeconfig_update_kb_datablock(slot_colors, slot_offset(slot), sizeof(slot_colors));
}

void rgb_record_write_defaults(void) {
    eeconfig_update_kb_datablock(default_slots, slot_offset(0), sizeof(default_slots));
}

void rgb_record_init(uint8_t slot) {
    current_slot = slot < RGB_RECORD_SLOTS ? slot : 0;
    editing      = false;
    load_slot(current_slot);
}

void rgb_record_show(uint8_t slot) {
    if (slot >= RGB_RECORD_SLOTS) {
        return;
    }

    rgb_record_stop_edit();
    current_slot = slot;
    load_slot(current_slot);

    if (rgb_matrix_get_mode() != RGB_MATRIX_CUSTOM_PER_KEY_SLOT) {
        rgb_matrix_mode(RGB_MATRIX_CUSTOM_PER_KEY_SLOT);
    }
}

bool rgb_record_slot_visible(void) {
    // Switching the matrix off retains its selected effect.
    return rgb_matrix_is_enabled() && rgb_matrix_get_val() && rgb_matrix_get_mode() == RGB_MATRIX_CUSTOM_PER_KEY_SLOT;
}

// Editing starts from a blank slot and only works while the slot is shown.
void rgb_record_toggle_edit(void) {
    if (editing) {
        rgb_record_stop_edit();
    } else if (rgb_record_slot_visible()) {
        memset(slot_colors, 0, sizeof(slot_colors));
        editing = true;
    }
}

void rgb_record_stop_edit(void) {
    if (editing) {
        editing = false;
        save_slot(current_slot);
    }
}

bool rgb_record_is_editing(void) {
    return editing;
}

void rgb_record_cycle_key(uint8_t row, uint8_t col) {
    if (row >= MATRIX_ROWS || col >= MATRIX_COLS) {
        return;
    }

    uint16_t *color = &slot_colors[row][col];
    uint8_t   next  = 0;

    for (uint8_t i = 0; i < ARRAY_SIZE(colors); i++) {
        if (colors[i] == *color) {
            next = (i + 1) % ARRAY_SIZE(colors);
            break;
        }
    }
    *color = colors[next];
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
    uint8_t val = rgb_matrix_get_val();

    for (uint8_t row = 0; row < MATRIX_ROWS; row++) {
        for (uint8_t col = 0; col < MATRIX_COLS; col++) {
            uint8_t led = g_led_config.matrix_co[row][col];

            if (led != NO_LED && led >= led_min && led < led_max) {
                rgb_t rgb = slot_color_to_rgb(slot_colors[row][col], val);
                rgb_matrix_set_color(led, rgb.r, rgb.g, rgb.b);
            }
        }
    }
}
