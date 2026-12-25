// SPDX-License-Identifier: GPL-2.0-or-later
#include "matrix.h"
#include "sh68f90/delay.h"

_Static_assert(MATRIX_ROWS == 17 && MATRIX_COLS == 6, "Unexpected RK87 matrix size");

// Each PQMK row is one drive line, each column is one sense input.
// Only change bits belonging to the matrix. Other pins include the radio bus.
#include "sh68f90/ports.h"

#ifdef RK87_PWM
#    include "rk87_pwm.h"
#endif

// Also used by the RK87 PWM handler. The plain declaration makes the
// inline definition below the external one.
void matrix_window_deselect(void);

inline void matrix_window_deselect(void) {
    P6 = 0xff;
    P5 |= 0x87;
    P4 |= 0x6d;
}

void matrix_init_custom(void) {
    matrix_window_deselect();
#ifdef RK87_SPARE_DRIVES
    // Stock 2149 also scans two unused drives. Park both inactive on ANSI.
    P7 |= 0x10;
    P0 |= 0x20;
    P7PCR |= 0x10;
    P0PCR |= 0x20;
    P7CR |= 0x10;
    P0CR |= 0x20;
#endif
    P5CR &= ~0x18;
    P7CR &= ~0x0f;
    P6PCR = 0xff;
    P5PCR |= 0x9f;
    P4PCR |= 0x6d;
    P7PCR |= 0x0f;
    P6CR = 0xff;
    P5CR |= 0x87;
    P4CR |= 0x6d;
}

static inline uint8_t sense(void) {
    uint8_t pins = (P7 & 0x0f) | ((P5 & 0x18) << 1);
    return ~pins & 0x3f;
}

void matrix_window_select(uint8_t row) {
    // Constant masks compile to port-latch operations, avoiding pin reads.
    switch (row) {
        case 0:  P6 &= ~0x01; break;
        case 1:  P6 &= ~0x02; break;
        case 2:  P6 &= ~0x04; break;
        case 3:  P6 &= ~0x08; break;
        case 4:  P6 &= ~0x10; break;
        case 5:  P6 &= ~0x20; break;
        case 6:  P6 &= ~0x40; break;
        case 7:  P6 &= ~0x80; break;
        case 8:  P5 &= ~0x01; break;
        case 9:  P5 &= ~0x02; break;
        case 10: P5 &= ~0x04; break;
        case 11: P5 &= ~0x80; break;
        case 12: P4 &= ~0x01; break;
        case 13: P4 &= ~0x04; break;
        case 14: P4 &= ~0x08; break;
        case 15: P4 &= ~0x20; break;
        case 16: P4 &= ~0x40; break;
    }
}

// Six sense bits leave 0xff available for an unstable sample.
static inline uint8_t matrix_window_read_row(uint8_t row) {
    matrix_window_select(row);
    uint8_t first  = sense();
    uint8_t second = sense();
    matrix_window_deselect();
    return first == second ? first : 0xff;
}

#ifdef RK87_PWM
#    define MATRIX_WINDOW_SAMPLES 4
#    define MATRIX_WINDOW_SETTLE_NOPS 32
#    define MATRIX_WINDOW_DIRECT_DELAY() sh68f90_delay_iterations(RK87_DESELECT_DELAY)
#    include "matrix_window.h"

bool matrix_scan_custom(matrix_row_t current_matrix[]) {
    return matrix_window_scan(current_matrix, rk87_pwm_task());
}
#else
bool matrix_scan_custom(matrix_row_t current_matrix[]) {
    bool changed = false;
    for (uint8_t row = 0; row < MATRIX_ROWS; ++row) {
#    ifdef RK87_DESELECT_DELAY
        sh68f90_delay_iterations(RK87_DESELECT_DELAY);
#    endif
        uint8_t value = matrix_window_read_row(row);
        if (value != 0xff && value != current_matrix[row]) {
            current_matrix[row] = value;
            changed = true;
        }
    }
    return changed;
}
#endif

#ifdef LOW_POWER_ENABLE
#    include "low_power.h"

void low_power_matrix_arm(void) {
#    ifdef RK87_PWM
    sh68f90_pwm_stop();
#    endif
    // Sink87G 2101 at 0x5ec2. All 17 drives low, only senses pulled up.
    P6PCR = 0;
    P5PCR &= ~0x87;
    P4PCR &= ~0x6d;
    P6 = 0;
    P5 &= ~0x87;
    P4 &= ~0x6d;
    for (uint8_t bit = 0; bit < 4; ++bit)
        low_power_matrix_wake_line(0x70 + bit, LOW_POWER_EDGE_FALLING);
    low_power_matrix_wake_line(0x53, LOW_POWER_EDGE_FALLING);
    low_power_matrix_wake_line(0x54, LOW_POWER_EDGE_FALLING);
}

void low_power_matrix_disarm(void) {
    matrix_init_custom();
}
#endif
