// Copyright 2024 SDK (@sdk66)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

/*
 * The side light bar is the last 33 LEDs of the WS2812 chain, after the 88
 * per-key LEDs. rgblight drives it through this custom driver, which renders
 * into a buffer that the RGB matrix copies onto those LEDs every frame.
 *
 * The first 28 LEDs are two strips of 14 running in opposite directions, so
 * rgblight sees them as 14 LEDs, each mirrored onto both strips. The last
 * five LEDs (also used as the battery indicator) map one to one.
 */

#include "quantum.h"
#include "rgblight_drivers.h"
#include "side_light.h"

#define SIDE_LIGHT_MIRRORED 14

static rgb_t side_leds[SIDE_LIGHT_LED_COUNT];

static void side_set(uint8_t index, rgb_t color) {
    if (index < SIDE_LIGHT_LED_COUNT) {
        side_leds[index] = color;
    }
}

static void side_light_init(void) {}

static void side_light_set_color(int index, uint8_t red, uint8_t green, uint8_t blue) {
    rgb_t color = {.r = red, .g = green, .b = blue};

    if (index < 0) {
        return;
    }
    if (index < SIDE_LIGHT_MIRRORED) {
        side_set(index, color);
        side_set(2 * SIDE_LIGHT_MIRRORED - 1 - index, color);
    } else {
        side_set(index + SIDE_LIGHT_MIRRORED, color);
    }
}

static void side_light_set_color_all(uint8_t red, uint8_t green, uint8_t blue) {
    for (uint8_t i = 0; i < RGBLIGHT_LED_COUNT; i++) {
        side_light_set_color(i, red, green, blue);
    }
}

static void side_light_flush(void) {}

const rgblight_driver_t rgblight_driver = {
    .init          = side_light_init,
    .set_color     = side_light_set_color,
    .set_color_all = side_light_set_color_all,
    .flush         = side_light_flush,
};

// The stock firmware's fastest rainbow swirl moves three times as fast.
const uint8_t RGBLED_RAINBOW_SWIRL_INTERVALS[] PROGMEM = {100, 50, 7};

void side_light_render(void) {
    for (uint8_t i = 0; i < SIDE_LIGHT_LED_COUNT; i++) {
        rgb_matrix_set_color(SIDE_LIGHT_FIRST_LED + i, side_leds[i].r, side_leds[i].g, side_leds[i].b);
    }
}
