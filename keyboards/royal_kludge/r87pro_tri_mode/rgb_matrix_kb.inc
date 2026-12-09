// Copyright 2024 yangzheng20003 (@yangzheng20003)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

RGB_MATRIX_EFFECT(PER_KEY_SLOT)

#ifdef RGB_MATRIX_CUSTOM_EFFECT_IMPLS

void rgb_record_render(uint8_t led_min, uint8_t led_max);

// Shows the selected custom per-key lighting slot; see rgb_record.c.
static bool PER_KEY_SLOT(effect_params_t *params) {
    RGB_MATRIX_USE_LIMITS(led_min, led_max);
    rgb_record_render(led_min, led_max);
    return rgb_matrix_check_finished_leds(led_max);
}

#endif // RGB_MATRIX_CUSTOM_EFFECT_IMPLS
