// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
#include <string.h>

// Preserve both address spaces for dual-DPTR copies. Stock SDCC's
// generic memcpy can stall foreground polling for several milliseconds.
#if defined(__clang__)
#    define mcs51_xram_copy(dst, src, len) __builtin_memcpy(dst, src, len)
#elif defined(PQMK_NATIVE_SDCC)
#    define mcs51_xram_copy(dst, src, len) memcpy(dst, src, len)
#else
static inline void mcs51_xram_copy(__xdata uint8_t *dst, const __xdata uint8_t *src, uint16_t len) {
    __xdata uint8_t *end = dst + len;
    while (dst != end) *dst++ = *src++;
}
#endif
