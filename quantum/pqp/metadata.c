// SPDX-License-Identifier: GPL-2.0-or-later
// Compile with the target flags. The generator reads these sections without
// executing MCU code or linking the temporary object into the firmware.
#include QMK_KEYBOARD_H
#ifdef PQP_POWER_ENABLE
#    include "low_power.h"
#endif
#ifdef PQP_STATIC_LAYERS
#    define PQP_LAYER_COUNT PQP_STATIC_LAYERS
#    define PQP_MACRO_COUNT 0
#    define PQP_MACRO_BYTES 0
#else
#    include "nvm_eeprom_dynamic_keymap_internal.h"
#    define PQP_LAYER_COUNT DYNAMIC_KEYMAP_LAYER_COUNT
#    define PQP_MACRO_COUNT DYNAMIC_KEYMAP_MACRO_COUNT
#    define PQP_MACRO_BYTES DYNAMIC_KEYMAP_MACRO_EEPROM_SIZE
#endif
#ifdef SUPERLUMI_ENABLE
#    include "superlumi.h"
#else
#    define SUPERLUMI_MAX_IMAGE 0
#endif
#ifdef CONFIRMATION_ENABLE
#    include "confirmation/confirmation.h"
#endif
#ifndef CONFIRMATION_KEY
#    define CONFIRMATION_KEY 255, 255
#endif
#ifndef CONFIRMATION_WITH
#    define CONFIRMATION_WITH 255, 255
#endif
#ifndef RGB_MATRIX_ENABLE
#    define RGB_MATRIX_MAXIMUM_BRIGHTNESS 0
#endif
#ifndef ENCODER_MAP_ENABLE
#    define PQP_ENCODERS 0
#else
#    define PQP_ENCODERS NUM_ENCODERS
#endif
const unsigned char pqp_meta[] __attribute__((section(".pqpmeta"))) = {
    MATRIX_ROWS, MATRIX_COLS, PQP_LAYER_COUNT, PQP_ENCODERS, PQP_MACRO_COUNT,
    PQP_MACRO_BYTES & 255, PQP_MACRO_BYTES >> 8,
    SUPERLUMI_MAX_IMAGE & 255, SUPERLUMI_MAX_IMAGE >> 8,
#ifdef PQP_EEPROM_SHADOW
    1,
#else
    0,
#endif
    CONFIRMATION_KEY, CONFIRMATION_WITH, RGB_MATRIX_MAXIMUM_BRIGHTNESS,
#ifdef PQP_BOOTLOADER_ENABLE
    1,
#else
    0,
#endif
#ifdef WIRELESS_DRIVER_LINKER
    1,
#else
    0,
#endif
#ifdef DYNAMIC_TAPPING_TERM_ENABLE
    DYNAMIC_TAPPING_TERM_MAX & 255, DYNAMIC_TAPPING_TERM_MAX >> 8,
#else
    0, 0,
#endif
#ifdef PQP_DYNAMIC
    // Bit 0 marks presence. Higher bits become the rule capabilities.
#    ifdef EXTRAKEY_ENABLE
    2 |
#    endif
#    ifdef MOUSEKEY_ENABLE
    4 |
#    endif
    1,
#else
    0,
#endif
#ifdef PQP_POWER_ENABLE
    1,
    LOW_POWER_STOP_TIMEOUT & 255, ((uint32_t)LOW_POWER_STOP_TIMEOUT >> 8) & 255,
    ((uint32_t)LOW_POWER_STOP_TIMEOUT >> 16) & 255, (uint32_t)LOW_POWER_STOP_TIMEOUT >> 24,
#else
    0, 0, 0, 0, 0,
#endif
#ifdef PQP_ANALOG
    1,
#else
    0,
#endif
#ifdef PQP_EXTENDED_DIAGNOSTICS
    1,
#else
    0,
#endif
};
const char pqp_effects[] __attribute__((section(".pqpeffects"))) = QMK_KEYCODES_VERSION "\0"
#ifdef RGB_MATRIX_ENABLE
#    define RGB_MATRIX_EFFECT(name, ...) #name "\0"
// Keep the order of enum rgb_matrix_effects, including module and custom effects.
#    include "rgb_matrix_effects.inc"
#    ifdef COMMUNITY_MODULES_ENABLE
#        include "rgb_matrix_community_modules.inc"
#    endif
#    ifdef RGB_MATRIX_CUSTOM_KB
#        include "rgb_matrix_kb.inc"
#    endif
#    ifdef RGB_MATRIX_CUSTOM_USER
#        include "rgb_matrix_user.inc"
#    endif
#    undef RGB_MATRIX_EFFECT
#    ifdef SUPERLUMI_ENABLE
    "SuperLumi\0"
#    endif
#endif
    "|\0"
#ifdef RGBLIGHT_ENABLE
#    define _RGBM_SINGLE_STATIC(name) #name "\0"
#    define _RGBM_SINGLE_DYNAMIC(name) #name "\0"
#    define _RGBM_MULTI_STATIC(name) #name "\0"
#    define _RGBM_MULTI_DYNAMIC(name) #name "\0"
#    define _RGBM_TMP_STATIC(n, name) #name "\0"
#    define _RGBM_TMP_DYNAMIC(n, name) #name "\0"
#    include "rgblight_modes.h"
#endif
    ;
#if defined(RGB_MATRIX_ENABLE) && defined(PQP_LED_HEADER)
#    define g_led_config pqp_led_data __attribute__((section(".pqpleds")))
#    include PQP_LED_HEADER
#endif
