// SPDX-License-Identifier: GPL-2.0-or-later
#include QMK_KEYBOARD_H
#include "pdio.h"
#include "rgb.h"

#if !defined(MATRIX_UNSELECT_DRIVE_HIGH) || DIODE_DIRECTION != COL2ROW
#    error "Fixed row outputs require driven-high COL2ROW scanning"
#endif
_Static_assert(MATRIX_COLS == 15 || MATRIX_COLS == 16, "Unknown One 3 matrix");
static const pin_t rows[] = MATRIX_ROW_PINS;
static const pin_t cols[] = MATRIX_COL_PINS;
static uint8_t     dips;

uint8_t ducky_dips(void) {
    return dips;
}

// The same four physical rows are shared with DIP switches on both PCBs.
void keyboard_pre_init_kb(void) {
    static const pin_t pins[] = {D0, D8, D9, D1};
    for (unsigned i = 0; i < 4; ++i)
        palSetLineMode(pins[i], PAL_MODE_INPUT_PULLUP);
    output(E9, false);
    waitInputPinDelay();
    for (unsigned i = 0; i < 4; ++i)
        if (!palReadLine(pins[i])) dips |= 1u << i;
    palSetLineMode(E9, PAL_MODE_INPUT);
    for (unsigned i = 0; i < MATRIX_ROWS; ++i)
        output(rows[i], true);
    for (unsigned i = 0; i < MATRIX_COLS; ++i)
        palSetLineMode(cols[i], PAL_MODE_INPUT_PULLUP);
    keyboard_pre_init_user();
}

// On the full-size board PB7 is the additional column.
#define B_MASK (MATRIX_COLS == 16 ? 0x89ffu : 0x897fu)
#define PA_PIN (PA->PIN)
#define PB_PIN (PB->PIN)
#define PE_PIN (PE->PIN)

// Do not round the settling interval up to an RTOS tick.
static inline void settle(unsigned us) {
    unsigned loops = us * (NUC126_HCLK / 4000000u);
    __asm__ volatile(".syntax unified\n 1: subs %0, #1\n bne 1b\n .syntax divided" : "+l"(loops)::"cc");
}
static __attribute__((noinline)) uint16_t ducky_read_columns(void) {
    // Sample each active-low port once. Keep keyboard.json in sync
    // with this order: PA3..0, PB0..4, PB8, PB11, PE2, PB15, PB5..6 and optional PB7.
    static const uint8_t reverse4[] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
    uint32_t             a          = ~PA_PIN;
    uint32_t             b          = ~PB_PIN;
    uint32_t             e          = ~PE_PIN;
    // Empty rows still sample every column and run the full release guard.
    if (!((a & 0x0fu) | (b & B_MASK) | (e & 4u))) return 0;
    return reverse4[a & 15u] | ((b & 0x1fu) << 4) | ((b & 0x100u) << 1) | ((b & 0x800u) >> 1) | ((e & 4u) << 9) | ((b & 0x8000u) >> 3) | ((b & (B_MASK & 0xe0u)) << 8);
}

static inline bool columns_high(void) {
    // NUC1261 GPIO PIN registers. Sample PA0..3, PB0..6 or 7, PB8/11/15, PE2.
    uint32_t a = PA_PIN;
    uint32_t b = PB_PIN;
    uint32_t e = PE_PIN;
    return (a & 0x0fu) == 0x0fu && (b & B_MASK) == B_MASK && (e & 4u);
}

// Check all column inputs with the rows driven high. Extend the delay
// to the standard 30 us if a column has not settled yet.
void matrix_output_unselect_delay(uint8_t row, bool pressed) {
    settle(3);
    if (!columns_high()) settle(27);
}

bool matrix_scan_custom(matrix_row_t current[]) {
#ifdef CONFIRMATION_ASYNC_FLUSH
    ducky_rgb_confirm();
#endif
    matrix_row_t changes = 0;
    for (uint8_t row = 0; row < MATRIX_ROWS; ++row) {
        pin_t pin = rows[row];
        palClearLine(pin);
        matrix_output_select_delay();
        matrix_row_t value = ducky_read_columns();
        palSetLine(pin);
        matrix_output_unselect_delay(row, value != 0);

        // Always scan all rows, even after the first change.
        changes |= current[row] ^ value;
        current[row] = value;
    }
    return changes != 0;
}
