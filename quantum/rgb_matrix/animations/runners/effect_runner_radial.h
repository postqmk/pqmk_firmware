// SPDX-License-Identifier: GPL-2.0-or-later
#if defined(RGB_MATRIX_PRECOMPUTE_GEOMETRY) && defined(RGB_MATRIX_RING_PHASES) && !defined(RGB_MATRIX_CENTER) && (defined(ENABLE_RGB_MATRIX_CYCLE_OUT_IN) || defined(ENABLE_RGB_MATRIX_CYCLE_SPIRAL))
#    define RGB_MATRIX_USE_RADIAL_TABLES
#    include "progmem.h"

// Precompute the geometry once per layout. Only the time offset changes per frame.
static bool effect_runner_radial(effect_params_t *params, bool spiral) {
#    ifdef ENABLE_RGB_MATRIX_CYCLE_OUT_IN
    static const uint8_t PROGMEM rings[RGB_MATRIX_LED_COUNT] = RGB_MATRIX_RING_PHASES;
#    endif
#    ifdef ENABLE_RGB_MATRIX_CYCLE_SPIRAL
    static const uint8_t PROGMEM angles[RGB_MATRIX_LED_COUNT] = RGB_MATRIX_SPIRAL_PHASES;
#    endif
    RGB_MATRIX_USE_LIMITS(led_min, led_max);
    uint8_t time = scale16by8(g_rgb_timer, rgb_matrix_config.speed / 2);
    for (uint8_t i = led_min; i < led_max; ++i) {
        RGB_MATRIX_TEST_LED_FLAGS();
        hsv_t hsv = rgb_matrix_config.hsv;
#    if defined(ENABLE_RGB_MATRIX_CYCLE_OUT_IN) && defined(ENABLE_RGB_MATRIX_CYCLE_SPIRAL)
        hsv.h = spiral ? pgm_read_byte(&angles[i]) - time : pgm_read_byte(&rings[i]) + time;
#    elif defined(ENABLE_RGB_MATRIX_CYCLE_SPIRAL)
        hsv.h = pgm_read_byte(&angles[i]) - time;
#    else
        hsv.h = pgm_read_byte(&rings[i]) + time;
#    endif
        rgb_t rgb = rgb_matrix_hsv_to_rgb(hsv);
        rgb_matrix_set_color(i, rgb.r, rgb.g, rgb.b);
    }
    return rgb_matrix_check_finished_leds(led_max);
}

#endif
