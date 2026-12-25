// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Include once, after defining matrix_window_read_row(row). Use one
// atomic byte per drive. A reading of 0xff means the sense inputs changed
// during sampling, in which case retain the previous reading.
_Static_assert(MATRIX_COLS < 8, "Reserve 0xff for unstable window samples");
_Static_assert(MATRIX_WINDOW_SAMPLES > 0 && MATRIX_WINDOW_SAMPLES <= MATRIX_ROWS, "Invalid window size");

static volatile __xdata uint8_t samples[MATRIX_ROWS];

// Only the dark interval belongs to the scanner. Walk all drives
// independently of the display slots, including the blank slot.
void matrix_scan_window(void) {
    static uint8_t next;
    uint8_t        row = next;
    for (uint8_t i = 0; i < MATRIX_WINDOW_SAMPLES; ++i) {
        // Allow the previous drive to settle. The foreground radio delay
        // uses bank 1 and cannot be called from this interrupt.
        // clang-format off
        __asm
            .rept MATRIX_WINDOW_SETTLE_NOPS
            nop
            .endm
        __endasm;
        // clang-format on
        uint8_t value = matrix_window_read_row(row);
        if (value != 0xff) samples[row] = value;
        if (++row == MATRIX_ROWS) row = 0;
    }
    next = row;
}

// Pass ownership once per foreground scan. Direct scans seed the cache
// before handing over to the interrupt, including on wake.
static inline bool matrix_window_scan(matrix_row_t current[], bool interrupt_owns_pins) {
    bool changed = false;
    for (uint8_t row = 0; row < MATRIX_ROWS; ++row) {
        uint8_t value;
        if (interrupt_owns_pins) {
            value = samples[row];
        } else {
            MATRIX_WINDOW_DIRECT_DELAY();
            value = matrix_window_read_row(row);
            if (value == 0xff) value = current[row];
            samples[row] = value;
        }
        if (value != current[row]) {
            current[row] = value;
            changed = true;
        }
    }
    return changed;
}
