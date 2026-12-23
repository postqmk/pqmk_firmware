RGB_MATRIX_EFFECT(SOLID_COLOR)
#ifdef RGB_MATRIX_CUSTOM_EFFECT_IMPLS

static bool rgb_matrix_render_uniform(effect_params_t* params, uint8_t value) {
    RGB_MATRIX_USE_LIMITS(led_min, led_max);

    hsv_t hsv = rgb_matrix_config.hsv;
    hsv.v     = value;
    rgb_t rgb = rgb_matrix_hsv_to_rgb(hsv);
    for (uint8_t i = led_min; i < led_max; i++) {
        RGB_MATRIX_TEST_LED_FLAGS();
        rgb_matrix_set_color(i, rgb.r, rgb.g, rgb.b);
    }
    return rgb_matrix_check_finished_leds(led_max);
}

bool SOLID_COLOR(effect_params_t* params) {
    return rgb_matrix_render_uniform(params, rgb_matrix_config.hsv.v);
}

#endif // RGB_MATRIX_CUSTOM_EFFECT_IMPLS
