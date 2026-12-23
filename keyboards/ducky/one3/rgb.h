// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdbool.h>

#ifdef RGB_MATRIX_ENABLE
#    include <stdint.h>
#    ifdef ONE3_INDICATOR_COUNT
void ducky_rgb_indicator(uint8_t index, uint8_t r, uint8_t g, uint8_t b);
#    endif
bool ducky_rgb_pause_storage(bool frame_boundary);
void ducky_rgb_resume_storage(void);
#    ifdef CONFIRMATION_ASYNC_FLUSH
void ducky_rgb_confirm(void);
#    endif
#else
static inline bool ducky_rgb_pause_storage(bool frame_boundary) {
    (void)frame_boundary;
    return true;
}
static inline void ducky_rgb_resume_storage(void) {}
#endif
