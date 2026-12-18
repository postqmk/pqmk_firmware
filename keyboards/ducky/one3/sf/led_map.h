// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Preserve ANSI script indices 0..66. Append ISO hash and the extra
// key beside left Shift. PQMK scans the bottom row first, the LEDs last.
// clang-format off
led_config_t g_led_config = {
    .matrix_co = {
        {57, 58, 59, NO_LED, NO_LED, 60, NO_LED, NO_LED, NO_LED, 61, 62, 63, 64, 65, 66},
        { 0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14},
        {15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29},
        {30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 67, 42, 43},
        {44, 68, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, NO_LED, 55, 56},
    },
    .point = {
        {0, 0}, {15, 0}, {29, 0}, {44, 0}, {59, 0}, {73, 0}, {88, 0}, {103, 0}, {118, 0}, {132, 0}, {147, 0}, {162, 0}, {176, 0}, {198, 0}, {220, 0},
        {4, 16}, {22, 16}, {37, 16}, {51, 16}, {66, 16}, {81, 16}, {95, 16}, {110, 16}, {125, 16}, {140, 16}, {154, 16}, {169, 16}, {184, 16}, {202, 16}, {220, 16},
        {6, 32}, {26, 32}, {40, 32}, {55, 32}, {70, 32}, {84, 32}, {99, 32}, {114, 32}, {129, 32}, {143, 32}, {158, 32}, {173, 32}, {196, 32}, {220, 32},
        {9, 48}, {33, 48}, {48, 48}, {62, 48}, {77, 48}, {92, 48}, {106, 48}, {121, 48}, {136, 48}, {151, 48}, {165, 48}, {187, 48}, {209, 48},
        {2, 64}, {20, 64}, {39, 64}, {94, 64}, {147, 64}, {162, 64}, {178, 64}, {195, 64}, {209, 64}, {224, 64},
        {187, 32}, {17, 48},
    },
    // Caps, both Shifts, Ctrl, GUI, Alt and Fn get the Alphas/Mods accent.
    .flags = {
        [0 ... 29]  = LED_FLAG_KEYLIGHT,
        [30]        = LED_FLAG_KEYLIGHT | LED_FLAG_MODIFIER,
        [31 ... 43] = LED_FLAG_KEYLIGHT,
        [44]        = LED_FLAG_KEYLIGHT | LED_FLAG_MODIFIER,
        [45 ... 54] = LED_FLAG_KEYLIGHT,
        [55]        = LED_FLAG_KEYLIGHT | LED_FLAG_MODIFIER,
        [56]        = LED_FLAG_KEYLIGHT,
        [57 ... 59] = LED_FLAG_KEYLIGHT | LED_FLAG_MODIFIER,
        [60]        = LED_FLAG_KEYLIGHT,
        [61 ... 63] = LED_FLAG_KEYLIGHT | LED_FLAG_MODIFIER,
        [64 ... 68] = LED_FLAG_KEYLIGHT,
    },
};

// clang-format on

// Packed physical row and channel. Space also drives slots 3, 4, 6, 7.
static const uint8_t led_hw[] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e,
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e,
    0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2d, 0x2e,
    0x30, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3d, 0x3e,
    0x40, 0x41, 0x42, 0x45, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e,
    0x2c, 0x31,
};
