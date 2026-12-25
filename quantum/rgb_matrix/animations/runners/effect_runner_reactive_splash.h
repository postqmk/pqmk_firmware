#pragma once

#ifdef RGB_MATRIX_KEYREACTIVE_ENABLED

typedef hsv_t (*reactive_splash_f)(hsv_t hsv, int16_t dx, int16_t dy, uint8_t dist, uint16_t tick);

// mcc51 can only pass eight bytes to an indirect call. Keep one
// shared LED loop and call the enabled built-in functions directly.
#    ifdef __MCC51__
#        if defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_WIDE) || defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_MULTIWIDE)
static hsv_t SOLID_REACTIVE_WIDE_math(hsv_t, int16_t, int16_t, uint8_t, uint16_t);
#        endif
#        if defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_CROSS) || defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_MULTICROSS)
static hsv_t SOLID_REACTIVE_CROSS_math(hsv_t, int16_t, int16_t, uint8_t, uint16_t);
#        endif
#        if defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_NEXUS) || defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_MULTINEXUS)
static hsv_t SOLID_REACTIVE_NEXUS_math(hsv_t, int16_t, int16_t, uint8_t, uint16_t);
#        endif
#        if defined(ENABLE_RGB_MATRIX_SPLASH) || defined(ENABLE_RGB_MATRIX_MULTISPLASH)
hsv_t SPLASH_math(hsv_t, int16_t, int16_t, uint8_t, uint16_t);
#        endif
#        if defined(ENABLE_RGB_MATRIX_SOLID_SPLASH) || defined(ENABLE_RGB_MATRIX_SOLID_MULTISPLASH)
hsv_t SOLID_SPLASH_math(hsv_t, int16_t, int16_t, uint8_t, uint16_t);
#        endif
#    endif

bool effect_runner_reactive_splash(uint8_t start, effect_params_t* params, reactive_splash_f effect_func) {
    RGB_MATRIX_USE_LIMITS(led_min, led_max);

    uint8_t count = g_last_hit_tracker.count;
    uint8_t speed = qadd8(rgb_matrix_config.speed, 1);
    uint8_t first = start;
#    ifdef __MCC51__
    // Hits are oldest first. Skip the faded prefix once per slice, keeping
    // the original ages for other effects and changes of speed.
    uint16_t end = 255;
#        if defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_NEXUS) || defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_MULTINEXUS)
    if (effect_func == &SOLID_REACTIVE_NEXUS_math) end += 72;
#        endif
#        if defined(ENABLE_RGB_MATRIX_SPLASH) || defined(ENABLE_RGB_MATRIX_MULTISPLASH)
    if (effect_func == &SPLASH_math) end += 255;
#        endif
#        if defined(ENABLE_RGB_MATRIX_SOLID_SPLASH) || defined(ENABLE_RGB_MATRIX_SOLID_MULTISPLASH)
    if (effect_func == &SOLID_SPLASH_math) end += 255;
#        endif
    while (first < count && scale16by8(g_last_hit_tracker.tick[first], speed) >= end) {
        ++first;
    }
#    endif
    for (uint8_t i = led_min; i < led_max; i++) {
        RGB_MATRIX_TEST_LED_FLAGS();
        hsv_t hsv = rgb_matrix_config.hsv;
        hsv.v     = 0;
#    if defined(__MCC51__) && (defined(ENABLE_RGB_MATRIX_SPLASH) || defined(ENABLE_RGB_MATRIX_MULTISPLASH))
        // Each faded splash still adds 255 to the hue.
        if (effect_func == &SPLASH_math) hsv.h -= first - start;
#    endif
        for (uint8_t j = first; j < count; j++) {
            int16_t  dx   = g_led_config.point[i].x - g_last_hit_tracker.x[j];
            int16_t  dy   = g_led_config.point[i].y - g_last_hit_tracker.y[j];
            uint8_t  dist = sqrt16((uint16_t)dx * dx + (uint16_t)dy * dy);
            uint16_t tick = scale16by8(g_last_hit_tracker.tick[j], speed);
#    ifdef __MCC51__
#        if defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_WIDE) || defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_MULTIWIDE)
            if (effect_func == &SOLID_REACTIVE_WIDE_math) {
                hsv = SOLID_REACTIVE_WIDE_math(hsv, dx, dy, dist, tick);
                continue;
            }
#        endif
#        if defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_CROSS) || defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_MULTICROSS)
            if (effect_func == &SOLID_REACTIVE_CROSS_math) {
                hsv = SOLID_REACTIVE_CROSS_math(hsv, dx, dy, dist, tick);
                continue;
            }
#        endif
#        if defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_NEXUS) || defined(ENABLE_RGB_MATRIX_SOLID_REACTIVE_MULTINEXUS)
            if (effect_func == &SOLID_REACTIVE_NEXUS_math) {
                hsv = SOLID_REACTIVE_NEXUS_math(hsv, dx, dy, dist, tick);
                continue;
            }
#        endif
#        if defined(ENABLE_RGB_MATRIX_SPLASH) || defined(ENABLE_RGB_MATRIX_MULTISPLASH)
            if (effect_func == &SPLASH_math) {
                hsv = SPLASH_math(hsv, dx, dy, dist, tick);
                continue;
            }
#        endif
#        if defined(ENABLE_RGB_MATRIX_SOLID_SPLASH) || defined(ENABLE_RGB_MATRIX_SOLID_MULTISPLASH)
            if (effect_func == &SOLID_SPLASH_math) {
                hsv = SOLID_SPLASH_math(hsv, dx, dy, dist, tick);
                continue;
            }
#        endif
#    else
            hsv           = effect_func(hsv, dx, dy, dist, tick);
#    endif
        }
        hsv.v     = scale8(hsv.v, rgb_matrix_config.hsv.v);
        rgb_t rgb = rgb_matrix_hsv_to_rgb(hsv);
        rgb_matrix_set_color(i, rgb.r, rgb.g, rgb.b);
    }
    return rgb_matrix_check_finished_leds(led_max);
}

#endif // RGB_MATRIX_KEYREACTIVE_ENABLED
