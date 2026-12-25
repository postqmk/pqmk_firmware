// SPDX-License-Identifier: GPL-2.0-or-later
// PWM0, 1 and 2 drive P3, P2 and P1. One shared matrix drive per
// slot, six GRB triples per drive, followed by one blank slot per frame.
#include "pwm_matrix.h"
#include "sh68f90_pwm_config.h"
#include "rgb_matrix.h"
#include "xram.h"
#include "timer.h"
#ifdef CONFIRMATION_ASYNC_FLUSH
#    include "confirmation/confirmation.h"
#endif

#include "sh68f90/ports.h"
__sfr __at(0xa8) IEN0;
__sfr __at(0xa9) IEN1;

// SH68F90 section 8.2. Always write high byte first, including zero.
static volatile __xdata __at(0xff80) uint8_t control[18];
static volatile __xdata __at(0xff98) uint8_t period_l[3];
static volatile __xdata __at(0xff9c) uint8_t period_h[3];
static volatile __xdata __at(0xffa0) uint8_t start_l[18];
static volatile __xdata __at(0xffb8) uint8_t start_h[18];
static volatile __xdata __at(0xffd0) uint8_t end_l[18];
static volatile __xdata __at(0xffe8) uint8_t end_h[18];

enum { PERIOD = SH68F90_PWM_PERIOD, START = SH68F90_PWM_START, MAX_WIDTH = SH68F90_PWM_WIDTH, CHANNELS = 18 };
_Static_assert(PERIOD <= 255 && START > 0 && MAX_WIDTH > 0 && START + MAX_WIDTH < PERIOD, "Invalid PWM timing");
_Static_assert(MATRIX_ROWS * 6 <= 256, "PWM pixel indices must fit in one byte");
enum { ENABLE = 0x80, IRQ = 0x40, WRAP = 0x20, OUTPUT = 8, DIV32 = 5 };

static uint8_t          frame[2][MATRIX_ROWS + 1][CHANNELS];
static volatile uint8_t blank, front, pending, slot, heartbeat;
static uint8_t          canvas; // Index of the latest image, even while PWM is stopped.
static bool             running, starting, failed, previous_ea;
static uint16_t         last_irq;

// Comparator settings latch at rollover. Scan while all channels are
// dark, select this LED row, then load the NEXT slot.
void sh68f90_pwm_irq(void) __interrupt(8) {
    matrix_window_deselect();
    control[0] = ENABLE | IRQ | OUTPUT | DIV32;
    matrix_scan_window();
    uint8_t row = slot;
    if (row < MATRIX_ROWS) {
        matrix_window_select(row);
        ++row;
    } else {
        row = 0;
        if (pending) {
            blank = 0;
            front ^= 1;
            pending = 0;
        }
    }
    slot = row;
    // The last row of both buffers stays blank. Constant addresses avoid
    // two 16-bit index calculations per channel on the 8051.
    if (blank) row = MATRIX_ROWS;
    const volatile __xdata uint8_t *src = (const volatile __xdata uint8_t *)(front ? frame[1][row] : frame[0][row]);
#define LOAD_CHANNEL(n)               \
    do {                              \
        uint8_t end = START + src[n]; \
        end_h[n]    = 0;              \
        end_l[n]    = end;            \
    } while (0)
#define LOAD_TRIPLE(n)       \
    do {                     \
        LOAD_CHANNEL(n);     \
        LOAD_CHANNEL(n + 1); \
        LOAD_CHANNEL(n + 2); \
    } while (0)
    LOAD_TRIPLE(0);
    LOAD_TRIPLE(3);
    LOAD_TRIPLE(6);
    LOAD_TRIPLE(9);
    LOAD_TRIPLE(12);
    LOAD_TRIPLE(15);
#undef LOAD_TRIPLE
#undef LOAD_CHANNEL
    heartbeat = 1;
}

void sh68f90_pwm_stop(void) {
    if (!running && !starting) return;
    if (running) {
        IEN1 &= ~2; // EPWM0. Leave other enabled interrupts alone.
        if (!previous_ea && !(IEN0 & 0x7f) && !(IEN1 & 0x7f)) IEN0 &= ~0x80;
    }
    control[0] = control[6] = control[12] = 0;
    matrix_window_deselect();
    running = starting = false;
}

// A flash command stalls the CPU. Don't repeat a PWM pulse on one drive.
void sh68f90_eeprom_before_write(void) {
    sh68f90_pwm_stop();
}

static void start_clock(void) {
    P1 = P2 = P3 = 0;
    // A drive unlock covers only the immediately following instruction.
    uint8_t saved = IEN0;
    IEN0 &= ~0x80;
    SH68F90_DRIVE(P1, SH68F90_PWM_DRIVE);
    SH68F90_DRIVE(P2, SH68F90_PWM_DRIVE);
    SH68F90_DRIVE(P3, SH68F90_PWM_DRIVE);
    IEN0 = saved;
    P1CR = P2CR = P3CR = 0x3f;
    for (uint8_t i = 0; i < 3; ++i) {
        period_h[i] = 0;
        period_l[i] = PERIOD;
    }
    // Prove the clock is ticking before handing over the switch matrix.
    control[0] = ENABLE | DIV32;
    starting   = true;
}

static void start_rows(void) {
    control[0] = 0;
    for (uint8_t i = 0; i < CHANNELS; ++i) {
        control[i] = OUTPUT;
        start_h[i] = 0;
        start_l[i] = START;
        end_h[i]   = 0;
        end_l[i]   = START;
    }
    // Keep using the zero-filled idle row until a complete frame arrives.
    blank                       = 1;
    front                       = canvas ^ 1;
    pending = heartbeat = 0;
    slot                        = MATRIX_ROWS;
    running                     = true;
    starting                    = false;
    previous_ea                 = IEN0 & 0x80;
    IEN1                       |= 2; // EPWM0
    control[0]                  = ENABLE | IRQ | OUTPUT | DIV32;
    control[6]                  = ENABLE | OUTPUT | DIV32;
    control[12]                 = ENABLE | OUTPUT | DIV32;
    IEN0                       |= 0x80;
}

static const uint8_t pixel[] = SH68F90_PWM_PIXELS;
typedef char sh68f90_pixel_count_must_match[sizeof(pixel) == RGB_MATRIX_LED_COUNT ? 1 : -1];

static void init(void) {}

static inline uint8_t duty(uint8_t value) {
    // Scale 0..255 to the configured pulse width, retaining the guard before rollover.
    return ((uint16_t)value * MAX_WIDTH + 128) >> 8;
}

// A single-byte store withdraws any unconsumed publication. If the
// idle ISR ran before the store, front names the latest image. If it
// runs afterwards, it cannot swap again until the next flush.
static __xdata uint8_t *begin_update(bool preserve) {
    pending = 0;

    uint8_t          active = front;
    __xdata uint8_t *dst    = active ? (__xdata uint8_t *)&frame[0] : (__xdata uint8_t *)&frame[1];
    if (canvas == active) {
        canvas ^= 1;
        if (preserve) {
            // Start partial renders from the last displayed image. Never
            // copy or write the extra idle row.
            const __xdata uint8_t *src = active ? (const __xdata uint8_t *)&frame[1] : (const __xdata uint8_t *)&frame[0];
            mcs51_xram_copy(dst, src, MATRIX_ROWS * CHANNELS);
        }
    }
    return dst;
}

void sh68f90_pwm_set_pixel(uint8_t slot, uint8_t r, uint8_t g, uint8_t b) {
    if (slot >= MATRIX_ROWS * 6) return;
    __xdata uint8_t *out = begin_update(true) + (uint16_t)slot * 3;
    out[0]               = duty(g);
    out[1]               = duty(r);
    out[2]               = duty(b);
}

static void set_color(int index, uint8_t r, uint8_t g, uint8_t b) {
    if ((unsigned)index < RGB_MATRIX_LED_COUNT) sh68f90_pwm_set_pixel(pixel[index], r, g, b);
}

static void set_color_all(uint8_t r, uint8_t g, uint8_t b) {
    if (!(r | g | b)) {
        memset((void *)begin_update(false), 0, MATRIX_ROWS * CHANNELS);
        return;
    }
    for (uint8_t i = 0; i < RGB_MATRIX_LED_COUNT; ++i)
        set_color(i, r, g, b);
}

static void flush(void) {
    // When pending is clear the ISR cannot change front. A duplicate
    // flush after a swap must never publish the stale buffer.
    if (running && !pending && canvas != front) {
#ifdef CONFIRMATION_ASYNC_FLUSH
        // Capture the indicator before the ISR can publish this canvas.
        confirmation_queued();
#endif
        pending = 1;
    }
}

const rgb_matrix_driver_t rgb_matrix_driver = {init, set_color, set_color_all, flush};

bool sh68f90_pwm_task(bool enabled) {
    if (!enabled) {
        sh68f90_pwm_stop();
        failed = false;
        return false;
    }
    if (failed) {
#ifdef CONFIRMATION_ASYNC_FLUSH
        confirmation_lighting_off();
#endif
        return false;
    }
    uint16_t now = timer_read();
    if (!running && !starting) {
        start_clock();
        last_irq = now;
        return false;
    }
    if (starting && (control[0] & WRAP)) {
        start_rows();
        last_irq = now;
    }
    if (heartbeat) {
        heartbeat = 0;
        last_irq  = now;
    } else if ((uint16_t)(now - last_irq) >= 16) {
        // Keep typing even if the PWM clock or its interrupt has failed.
        sh68f90_pwm_stop();
#ifdef CONFIRMATION_ASYNC_FLUSH
        confirmation_lighting_off();
#endif
        failed = true;
        return false;
    }
    if (!running) return false;
#ifdef CONFIRMATION_ASYNC_FLUSH
    // A flush only queues a frame. Acknowledge it in the foreground
    // once the idle-slot ISR has actually switched to that canvas.
    if (!pending && canvas == front) confirmation_flushed();
#endif
    return true;
}
