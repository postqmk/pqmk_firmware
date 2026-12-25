// Copyright 2024 yangzheng20003 (@yangzheng20003)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef RGB_MATRIX_SLOT_ENABLE
RGB_MATRIX_EFFECT(PER_KEY_SLOT)

#ifdef RGB_MATRIX_CUSTOM_EFFECT_IMPLS

#    include "rgb_record.h"

// Shows the selected custom per-key lighting slot; see rgb_record.c.
static bool PER_KEY_SLOT(effect_params_t *params) {
    RGB_MATRIX_USE_LIMITS(led_min, led_max);
    // Auxiliary LEDs have no matrix position. Remove the previous frame
    // before painting the keys and letting the board add its indicators.
    if (!led_min) rgb_matrix_set_color_all(0, 0, 0);
    rgb_record_render(led_min, led_max);
    return rgb_matrix_check_finished_leds(led_max);
}

#endif // RGB_MATRIX_CUSTOM_EFFECT_IMPLS
#endif
