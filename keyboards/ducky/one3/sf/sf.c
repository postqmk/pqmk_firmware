// SPDX-License-Identifier: GPL-2.0-or-later
#include QMK_KEYBOARD_H

#if defined(VIA_ENABLE) && defined(RGB_MATRIX_ENABLE)
#    include "via.h"

// VIA's first layout option selects which physical LEDs are present.
void via_set_layout_options_kb(uint32_t value) {
    bool iso                                          = value & 1u;
    g_led_config.flags[g_led_config.matrix_co[2][13]] = iso ? LED_FLAG_NONE : LED_FLAG_KEYLIGHT;
    g_led_config.flags[g_led_config.matrix_co[3][12]] = iso ? LED_FLAG_KEYLIGHT : LED_FLAG_NONE;
    g_led_config.flags[g_led_config.matrix_co[4][1]]  = iso ? LED_FLAG_KEYLIGHT : LED_FLAG_NONE;
    g_led_config.point[g_led_config.matrix_co[3][13]] = iso ? (led_point_t){204, 24} : (led_point_t){198, 32};
    g_led_config.point[g_led_config.matrix_co[4][0]].x = iso ? 2 : 9;
}

bool rgb_matrix_indicators_kb(void) {
    bool result = rgb_matrix_indicators_user();
    // Solid colors and manual mixes can fill even the unused footprints.
    if (g_led_config.flags[g_led_config.matrix_co[2][13]] == LED_FLAG_NONE) {
        rgb_matrix_set_color(g_led_config.matrix_co[2][13], 0, 0, 0);
    } else {
        rgb_matrix_set_color(g_led_config.matrix_co[3][12], 0, 0, 0);
        rgb_matrix_set_color(g_led_config.matrix_co[4][1], 0, 0, 0);
    }
    return result;
}
#endif
