/* Copyright 2017 Jason Williams
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "color.h"
#include "led_tables.h"
#include "progmem.h"
#include "util.h"

// Passing the colors by address lets SDCC inline the conversion without
// copying three-byte structs through several return buffers.
static inline void hsv_to_rgb_impl(const hsv_t *hsv, rgb_t *rgb, bool use_cie) {
    uint8_t  region, remainder, p, q, t;
    uint16_t h = hsv->h, s = hsv->s, v = hsv->v;

#ifdef USE_CIE1931_CURVE
    if (use_cie) v = pgm_read_byte(&CIE1931_CURVE[v]);
#else
    (void)use_cie;
#endif
    if (s == 0) {
        rgb->r = rgb->g = rgb->b = v;
        return;
    }

    // Exact division by 255 for 0..1530 without a software divide on
    // the 8051. Subtracting 255 adds one in the low byte.
    uint16_t scaled = h * 6;
    region          = (scaled + 1 + (scaled >> 8)) >> 8;
    remainder       = (uint8_t)(scaled + region);

    p = (v * (255 - s)) >> 8;
    q = (v * (255 - ((s * remainder) >> 8))) >> 8;
    t = (v * (255 - ((s * (255 - remainder)) >> 8))) >> 8;

    switch (region) {
        case 6:
        case 0:
            rgb->r = v;
            rgb->g = t;
            rgb->b = p;
            break;
        case 1:
            rgb->r = q;
            rgb->g = v;
            rgb->b = p;
            break;
        case 2:
            rgb->r = p;
            rgb->g = v;
            rgb->b = t;
            break;
        case 3:
            rgb->r = p;
            rgb->g = q;
            rgb->b = v;
            break;
        case 4:
            rgb->r = t;
            rgb->g = p;
            rgb->b = v;
            break;
        default:
            rgb->r = v;
            rgb->g = p;
            rgb->b = q;
            break;
    }
}

rgb_t hsv_to_rgb(hsv_t hsv) {
    rgb_t rgb;
    hsv_to_rgb_impl(&hsv, &rgb, true);
    return rgb;
}

rgb_t hsv_to_rgb_nocie(hsv_t hsv) {
    rgb_t rgb;
    hsv_to_rgb_impl(&hsv, &rgb, false);
    return rgb;
}

#ifdef RGB_MATRIX_ENABLE
__attribute__((weak)) rgb_t rgb_matrix_hsv_to_rgb(hsv_t hsv) {
    rgb_t rgb;
    hsv_to_rgb_impl(&hsv, &rgb, true);
    return rgb;
}
#endif
