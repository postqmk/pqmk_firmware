// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef ENABLE_RGB_MATRIX_HELD_KEYS
RGB_MATRIX_EFFECT(HELD_KEYS)
#ifdef RGB_MATRIX_CUSTOM_EFFECT_IMPLS
#    include "matrix.h"
// Render one physical drive per pass, including keys held before entry.
static bool HELD_KEYS(effect_params_t *params) {
    uint8_t      row  = params->iter;
    matrix_row_t held = matrix_get_row(row);
    // Start with a blank canvas, including unmapped LEDs and underglow.
    if (!row) rgb_matrix_set_color_all(0, 0, 0);
    if (held) {
        rgb_t rgb = rgb_matrix_hsv_to_rgb(rgb_matrix_config.hsv);
        for (uint8_t col = 0; col < MATRIX_COLS; ++col) {
            if (!(held & ((matrix_row_t)1 << col))) continue;
            uint8_t leds[LED_HITS_TO_REMEMBER];
            uint8_t count = rgb_matrix_map_row_column_to_led(row, col, leds);
            for (uint8_t n = 0; n < count; ++n) {
                uint8_t i = leds[n];
                RGB_MATRIX_TEST_LED_FLAGS();
                rgb_matrix_set_color(i, rgb.r, rgb.g, rgb.b);
            }
        }
    }
    return row + 1 < MATRIX_ROWS;
}
#endif
#endif
