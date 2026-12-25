// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "color.h"

// Only the effect being rendered owns these arrays. Initialize a member
// on the first slice of a new effect, before reading any of its contents.
// clang-format off
#if defined(RGB_MATRIX_FRAMEBUFFER_EFFECTS) || \
    defined(ENABLE_RGB_MATRIX_PIXEL_FLOW) || \
    defined(ENABLE_RGB_MATRIX_PIXEL_FRACTAL) || \
    defined(ENABLE_RGB_MATRIX_STARLIGHT_SMOOTH) || \
    (defined(RGB_MATRIX_CUSTOM_KB) && defined(RGB_MATRIX_KB_SCRATCH)) || \
    (defined(RGB_MATRIX_CUSTOM_USER) && defined(RGB_MATRIX_USER_SCRATCH))
// clang-format on
#    define RGB_MATRIX_EFFECT_SCRATCH
typedef union {
#    ifdef RGB_MATRIX_FRAMEBUFFER_EFFECTS
    uint8_t frame[MATRIX_ROWS][MATRIX_COLS];
#        if defined(ENABLE_RGB_MATRIX_TYPING_HEATMAP) && defined(RGB_MATRIX_TYPING_HEATMAP_PER_LED) && !defined(RGB_MATRIX_TYPING_HEATMAP_SLIM)
#            define RGB_MATRIX_USE_LED_HEATMAP
    uint8_t heat[RGB_MATRIX_LED_COUNT];
#        endif
#    endif
#    ifdef ENABLE_RGB_MATRIX_PIXEL_FLOW
    rgb_t flow[RGB_MATRIX_LED_COUNT];
#    endif
#    ifdef ENABLE_RGB_MATRIX_PIXEL_FRACTAL
    bool fractal[MATRIX_ROWS][(MATRIX_COLS + 1) / 2];
#    endif
#    ifdef ENABLE_RGB_MATRIX_STARLIGHT_SMOOTH
    uint8_t phase_offsets[RGB_MATRIX_LED_COUNT];
#    endif
#    if defined(RGB_MATRIX_CUSTOM_KB) && defined(RGB_MATRIX_KB_SCRATCH)
    RGB_MATRIX_KB_SCRATCH kb;
#    endif
#    if defined(RGB_MATRIX_CUSTOM_USER) && defined(RGB_MATRIX_USER_SCRATCH)
    RGB_MATRIX_USER_SCRATCH user;
#    endif
} rgb_matrix_scratch_t;

extern rgb_matrix_scratch_t g_rgb_matrix_scratch;

#    ifdef RGB_MATRIX_FRAMEBUFFER_EFFECTS
// Preserve array indexing and sizeof for existing framebuffer effects.
#        define g_rgb_frame_buffer (g_rgb_matrix_scratch.frame)
#    endif
#endif
