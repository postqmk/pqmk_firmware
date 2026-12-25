// SPDX-License-Identifier: GPL-2.0-or-later
#if defined(RGB_MATRIX_PRECOMPUTE_GEOMETRY) && defined(RGB_MATRIX_RING_PHASES) && defined(RGB_MATRIX_SPIRAL_PHASES) && defined(RGB_MATRIX_PINWHEEL_PHASES) && !defined(RGB_MATRIX_CENTER)
#    include "progmem.h"
#    if defined(ENABLE_RGB_MATRIX_CYCLE_SPIRAL) || defined(ENABLE_RGB_MATRIX_BAND_SPIRAL_SAT) || defined(ENABLE_RGB_MATRIX_BAND_SPIRAL_VAL)
#        define RGB_MATRIX_USE_SPIRAL_TABLE
#    endif
#    if defined(ENABLE_RGB_MATRIX_CYCLE_PINWHEEL) || defined(ENABLE_RGB_MATRIX_BAND_PINWHEEL_SAT) || defined(ENABLE_RGB_MATRIX_BAND_PINWHEEL_VAL)
#        define RGB_MATRIX_USE_PINWHEEL_TABLE
#    endif
#    if defined(ENABLE_RGB_MATRIX_CYCLE_OUT_IN) || defined(RGB_MATRIX_USE_SPIRAL_TABLE) || defined(RGB_MATRIX_USE_PINWHEEL_TABLE)
#        define RGB_MATRIX_USE_RADIAL_TABLES

enum {
    RADIAL_RING,
    RADIAL_SPIRAL,
    RADIAL_SPIRAL_SAT,
    RADIAL_SPIRAL_VAL,
    RADIAL_PINWHEEL,
    RADIAL_PINWHEEL_SAT,
    RADIAL_PINWHEEL_VAL,
};

// Only the time offset changes per frame. Emit each layout table once.
static bool effect_runner_radial(effect_params_t *params, uint8_t mode) {
#        ifdef ENABLE_RGB_MATRIX_CYCLE_OUT_IN
    static const uint8_t PROGMEM rings[RGB_MATRIX_LED_COUNT] = RGB_MATRIX_RING_PHASES;
#        endif
#        ifdef RGB_MATRIX_USE_SPIRAL_TABLE
    static const uint8_t PROGMEM angles[RGB_MATRIX_LED_COUNT] = RGB_MATRIX_SPIRAL_PHASES;
#        endif
#        ifdef RGB_MATRIX_USE_PINWHEEL_TABLE
    static const uint8_t PROGMEM pinwheel[RGB_MATRIX_LED_COUNT] = RGB_MATRIX_PINWHEEL_PHASES;
#        endif
    RGB_MATRIX_USE_LIMITS(led_min, led_max);
    uint8_t time = scale16by8(g_rgb_timer, rgb_matrix_config.speed / 2);
    for (uint8_t i = led_min; i < led_max; ++i) {
        RGB_MATRIX_TEST_LED_FLAGS();
        hsv_t hsv = rgb_matrix_config.hsv;
#        ifdef ENABLE_RGB_MATRIX_CYCLE_OUT_IN
        if (mode == RADIAL_RING) hsv.h = pgm_read_byte(&rings[i]) + time;
#        endif
#        ifdef RGB_MATRIX_USE_SPIRAL_TABLE
        if (mode == RADIAL_SPIRAL || mode == RADIAL_SPIRAL_SAT || mode == RADIAL_SPIRAL_VAL) {
            uint8_t phase = pgm_read_byte(&angles[i]) - time;
            if (mode == RADIAL_SPIRAL) hsv.h = phase;
            else if (mode == RADIAL_SPIRAL_SAT) hsv.s = scale8(hsv.s + phase, hsv.s);
            else hsv.v = scale8(hsv.v + phase, hsv.v);
        }
#        endif
#        ifdef RGB_MATRIX_USE_PINWHEEL_TABLE
        if (mode == RADIAL_PINWHEEL || mode == RADIAL_PINWHEEL_SAT || mode == RADIAL_PINWHEEL_VAL) {
            uint8_t angle = pgm_read_byte(&pinwheel[i]);
            uint8_t phase = -time - angle * 3;
            if (mode == RADIAL_PINWHEEL) hsv.h = angle + time;
            else if (mode == RADIAL_PINWHEEL_SAT) hsv.s = scale8(hsv.s + phase, hsv.s);
            else hsv.v = scale8(hsv.v + phase, hsv.v);
        }
#        endif
        rgb_t rgb = rgb_matrix_hsv_to_rgb(hsv);
        rgb_matrix_set_color(i, rgb.r, rgb.g, rgb.b);
    }
    return rgb_matrix_check_finished_leds(led_max);
}

#    endif
#endif
