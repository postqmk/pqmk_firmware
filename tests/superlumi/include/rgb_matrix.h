// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

// Host stand-in for quantum/rgb_matrix/rgb_matrix.h: the parts the RGB matrix effects and the SuperLumi VM use,
// with the real types, colour conversion and lib8tion underneath. The layout comes from harness_layout.h, which the
// test generates from a keyboard's info.json.

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "harness_layout.h"
#include "rgb_matrix_types.h"
#include "color.h"
#include <lib/lib8tion/lib8tion.h>
#include "timer.h"

#ifndef RGB_MATRIX_LED_PROCESS_LIMIT
#    define RGB_MATRIX_LED_PROCESS_LIMIT ((RGB_MATRIX_LED_COUNT + 4) / 5)
#endif

struct rgb_matrix_limits_t {
    uint8_t led_min_index;
    uint8_t led_max_index;
};

struct rgb_matrix_limits_t rgb_matrix_get_limits(uint8_t iter);

#define RGB_MATRIX_USE_LIMITS_ITER(min, max, iter)                   \
    struct rgb_matrix_limits_t limits = rgb_matrix_get_limits(iter); \
    uint8_t                    min    = limits.led_min_index;        \
    uint8_t                    max    = limits.led_max_index;        \
    (void)min;                                                       \
    (void)max;

#define RGB_MATRIX_USE_LIMITS(min, max) RGB_MATRIX_USE_LIMITS_ITER(min, max, params->iter)

#define RGB_MATRIX_TEST_LED_FLAGS() \
    if (!HAS_ANY_FLAGS(g_led_config.flags[i], params->flags)) continue

static inline bool rgb_matrix_check_finished_leds(uint8_t led_idx) {
    return led_idx < RGB_MATRIX_LED_COUNT;
}

extern rgb_config_t      rgb_matrix_config;
extern uint32_t          g_rgb_timer;
extern led_config_t      g_led_config;
extern const led_point_t k_rgb_matrix_center;
#ifdef RGB_MATRIX_KEYREACTIVE_ENABLED
extern last_hit_t g_last_hit_tracker;
#endif
void rgb_matrix_forget_hits(void);
#ifdef RGB_MATRIX_FRAMEBUFFER_EFFECTS
extern uint8_t g_rgb_frame_buffer[MATRIX_ROWS][MATRIX_COLS];
#endif

// The harness has no effect enum; these stand in for the parts superlumi.c uses
#define RGB_MATRIX_SCRIPT 60 // saved modes are 6 bits
#define RGB_MATRIX_DEFAULT_MODE 1
#define RGB_MATRIX_MAXIMUM_BRIGHTNESS 200
void    rgb_matrix_mode(uint8_t mode);
void    eeconfig_force_flush_rgb_matrix(void);
void    rgb_matrix_mode_noeeprom(uint8_t mode);
uint8_t rgb_matrix_get_mode(void);
uint8_t rgb_matrix_is_enabled(void);

rgb_t   rgb_matrix_hsv_to_rgb(hsv_t hsv);
void    rgb_matrix_set_color(int index, uint8_t red, uint8_t green, uint8_t blue);
void    rgb_matrix_set_color_all(uint8_t red, uint8_t green, uint8_t blue);
uint8_t rgb_matrix_map_row_column_to_led(uint8_t row, uint8_t column, uint8_t *led_i);

#include "matrix.h"
