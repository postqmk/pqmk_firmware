// SPDX-License-Identifier: GPL-2.0-or-later
#include "gpio.h"
#include "timer.h"
#include "wait.h"
#include "sh68f90/delay.h"

__sfr __at(0x8f) REGCON;
__sfr __at(0xb1) RSTSTAT;
__sfr __at(0xb2) CLKCON;
__sfr __at(0xbc) PLLCON;
__sfr __at(0xc8) T2CON;
__sfr __at(0xc9) T2MOD;
__sfr __at(0xca) RCAP2L;
__sfr __at(0xcb) RCAP2H;
__sfr __at(0xcc) TL2;
__sfr __at(0xcd) TH2;

#ifdef __SDCC
// --no-xinit-opt also omits SDCC's XRAM clear. Clear the 4 KiB RAM bank
// before GSINIT initializes individual objects, using unpaged MOVX via DPTR.
uint8_t __sdcc_external_startup(void) {
    for (uint16_t addr = 1; addr < 0x1000; ++addr) {
        *(volatile __xdata uint8_t *)addr = 0;
    }
    return 0;
}
#endif

// Match the instruction timings of the RK87 2149 loop at 0xa809, including
// the watchdog write and the low-byte wrap path. Timer 2 isn't running yet
// during oscillator startup. Reserve bank 1 for the counter and limit.
// SDCC leaves the bank switch to naked functions. Saving PSW here keeps
// the cost fixed regardless of which registers are live in the SPI loop.
void sh68f90_delay_iterations(uint16_t count) __using(1) __naked {
    // clang-format off
    __asm
        push psw
        mov  psw, #0x08
        mov  r0, dpl
        mov  r1, dph
        clr  a
        mov  r2, a
        mov  r3, a
    00001$:
        clr  c
        mov  a, r2
        subb a, r0
        mov  a, r3
        subb a, r1
        jnc  00003$
        clr  a
        mov  _RSTSTAT, a
        .rept 23
        nop
        .endm
        inc  r2
        cjne r2, #0, 00002$
        inc  r3
    00002$:
        sjmp 00001$
    00003$:
        pop  psw
        ret
    __endasm;
    // clang-format on
}

void platform_setup(void) {
    // RK87 2149 at 0xa9e8 and the post-switch wait at 0xa918.
    RSTSTAT = 0;
    REGCON  = 1;
    CLKCON  = 0x08;
    sh68f90_delay_iterations(350);
    PLLCON = 0x02;
    sh68f90_delay_iterations(533);
    RSTSTAT = 0;
    PLLCON  = 0x03;
    CLKCON  = 0x0c;
    RSTSTAT = 0;
    sh68f90_delay_iterations(250);
    RSTSTAT = 0;
}

// Stock SH68F90 ISP entry, as used by RK87 update 2149 at 0xabc1.
// Hand off with interrupts disabled and both registers set in one sequence.
// This requires the original ISP bootloader in the top 4 KiB of flash.
void bootloader_jump(void) __naked {
    // clang-format off
    __asm
        clr  0xaf        ; EA
        mov  0xf0, #0xa5 ; B
        mov  a, #0x5a
        ljmp 0xff00
    __endasm;
    // clang-format on
}

#ifdef EEPROM_SH68F90
#    include "sh68f90/eeprom_sh68f90.h"
#endif

void mcu_reset(void) {
#ifdef EEPROM_SH68F90
    sh68f90_eeprom_flush();
#endif
    // Detach D+ before resetting so the host will enumerate us again.
    __asm
        clr  0xaf
        mov  0x91, #0x00
    __endasm;
    wait_ms(20);
    // SH68F90 manual §8.8.1: fetching opcode A5 requests an OVL reset,
    // independent of the watchdog option. Only the SH68F90 has this path.
    __asm
        .db 0xa5
    __endasm;
    for (;;) {}
}

volatile uint32_t timer_count;
static uint16_t   epoch;

static uint16_t ticks(void) {
    uint8_t hi, lo;
    do {
        hi = TH2;
        lo = TL2;
    } while (hi != TH2);
    return ((uint16_t)hi << 8) | lo;
}

void timer_clear(void) {
    epoch       = ticks();
    timer_count = 0;
}

void timer_init(void) {
    // Timer 2 free-runs at Fsys / 12 (2 MHz). Poll to keep ISRs off the stack.
    T2CON  = 0;
    T2MOD  = 0;
    RCAP2H = 0;
    RCAP2L = 0;
    TH2    = 0;
    TL2    = 0;
    T2CON  = 0x04;
    timer_clear();
}

uint32_t timer_read32(void) {
    // At 2 MHz, a high-byte advance of 1..6 bounds the elapsed time
    // to 1..1791 ticks, short of a millisecond. Equal high bytes can
    // also mean almost a full wrap, so always check those in full.
    uint8_t high_delta = TH2 - (epoch >> 8);
    if ((uint8_t)(high_delta - 1) < 6) return timer_count;

    // Sample at least once per 32.768 ms. Keep fractional milliseconds.
    uint16_t now = ticks();
    while ((uint16_t)(now - epoch) >= 2000) {
        epoch += 2000;
        ++timer_count;
    }
    return timer_count;
}

uint16_t timer_read(void) {
    return timer_read32();
}

void wait_us(uint16_t us) {
    while (us) {
        uint16_t span  = us > 1000 ? 1000 : us;
        uint16_t start = ticks();
        while ((uint16_t)(ticks() - start) < span * 2) {
        }
        RSTSTAT = 0;
        timer_read();
        us -= span;
    }
}

void wait_ms(uint16_t ms) {
    while (ms--)
        wait_us(1000);
}

// Keep the latch operation on a single SFR, even for a run-time pin.
// SFRs cannot be addressed indirectly on the 8051.
#define PORTS(OP)                  \
    uint8_t mask = 1u << (pin & 7); \
    switch (pin >> 4) {           \
        case 0: OP(P0); break;    \
        case 1: OP(P1); break;    \
        case 2: OP(P2); break;    \
        case 3: OP(P3); break;    \
        case 4: OP(P4); break;    \
        case 5: OP(P5); break;    \
        case 6: OP(P6); break;    \
        case 7: OP(P7); break;    \
    }
#define HIGH(p) p |= mask
#define LOW(p) p &= ~mask
#define READ(p) return p & mask
#define INPUT(p) p##CR &= ~mask; p##PCR &= ~mask
#define PULLUP(p) p##CR &= ~mask; p##PCR |= mask
#define OUTPUT(p) p##CR |= mask
inline void gpio_write_pin_high(pin_t pin) { PORTS(HIGH) }
inline void gpio_write_pin_low(pin_t pin) { PORTS(LOW) }
inline void gpio_set_pin_input(pin_t pin) { PORTS(INPUT) }
inline void gpio_set_pin_input_high(pin_t pin) { PORTS(PULLUP) }
inline void gpio_set_pin_output(pin_t pin) { PORTS(OUTPUT) }
inline bool gpio_read_pin(pin_t pin) {
    PORTS(READ)
    return false;
}
#undef HIGH
#undef LOW
#undef READ
#undef INPUT
#undef PULLUP
#undef OUTPUT
#undef PORTS

#ifdef LOW_POWER_ENABLE
#    include "low_power.h"
#    include "pin_defs.h"
#    include "suspend.h"
#    include "sh68f90/power.h"
#    ifdef SH68F90_USB_WAKE_PIN
#        include "usb_util.h"

inline bool usb_vbus_state(void) {
    return gpio_read_pin(SH68F90_USB_WAKE_PIN) || sh68f90_usb_active();
}
#    endif

__sfr __at(0x87) PCON;
__sfr __at(0x8e) SUSLO;
__sfr __at(0xa8) IEN0;
__sfr __at(0xa9) IEN1;
__sfr __at(0xb6) EXF0;
__sfr __at(0xba) IENC;
__sfr __at(0xe8) EXF1;

void suspend_wakeup_init(void) {
    suspend_wakeup_init_quantum();
}

bool platform_low_power_stop_supported(void) {
    return true;
}

static uint8_t armed[8], baseline[8];

void platform_low_power_arm(pin_t pin, low_power_edge_t edge) {
    uint8_t port = pin >> 4;
    if (port != 4 && port != 5 && port != 7) return;
    uint8_t mask = 1u << (pin & 7);
    armed[port] |= mask;
    // For single edges, a line already asserted must abort entry too.
    if (edge == LOW_POWER_EDGE_FALLING || (edge == LOW_POWER_EDGE_BOTH && gpio_read_pin(pin)))
        baseline[port] |= mask;
    else
        baseline[port] &= ~mask;
}

// INT40/41/44/45 are P7.0..3, INT42/43 are P4.2..3, INT46/47
// are P5.3..4. Use low level so a key already down still wakes us.
static uint8_t int4_mask(void) {
    return (armed[7] & 3) | ((armed[7] & 12) << 2) | (armed[4] & 12) | ((armed[5] & 24) << 3);
}

static void disarm(void) {
    armed[4] = armed[5] = armed[7] = 0;
}

// Interrupts are enabled only inside halt_cpu. Mask immediately on entry
// so a held level cannot retrigger before the matrix has been disarmed.
// Clearing A turns the PCON write into a no-op if we woke just before it.
static volatile __data uint8_t int4_flags;

void sh68f90_timer_wake(void) __interrupt(0) __naked {
    __asm
        clr  0xaf
        clr  a
        reti
    __endasm;
}

void sh68f90_matrix_wake(void) __interrupt(1) __naked {
    __asm
        clr  0xaf
        mov  _int4_flags, _EXF1
        clr  a
        reti
    __endasm;
}

void sh68f90_usb_wake(void) __interrupt(7) __naked {
    __asm
        clr  0xaf
        clr  a
        reti
    __endasm;
}

enum { IDLE_MODE = 1, POWER_DOWN = 2 };

static void halt_cpu(uint8_t mode) __naked {
    // SH68F90 section 8.9: consecutive writes, then at least three NOPs.
    __asm
        mov  a, dpl
        setb 0xaf
        mov  _SUSLO, #0x55
        orl  _PCON, a
        nop
        nop
        nop
        mov  _IEN0, #0
        mov  _IEN1, #0
        ret
    __endasm;
}

static void arm_int4(uint8_t mask) {
    int4_flags = 0;
    EXF0       = 0;
    EXF1       = 0;
    IENC       = mask;
}

void platform_low_power_idle(void) {
    low_power_matrix_arm();
    arm_int4(int4_mask());
    // Rebase the free-running counter without losing the sub-ms remainder.
    // The next overflow is 16384 ticks (8.192 ms) away. A matrix interrupt
    // can end the wait early. No periodic ISR runs during normal operation.
    timer_read();
    T2CON = 0;
    epoch += 0xc000u - ticks();
    TH2     = 0xc0;
    TL2     = 0;
    T2CON   = 4;
    RSTSTAT = 0;
    IEN1    = 0;
    IEN0    = 3; // INT4 and Timer 2
    halt_cpu(IDLE_MODE);
    T2CON &= ~0x80;
    IENC = 0;
    EXF1 = 0;
    timer_read();
    disarm();
    low_power_matrix_disarm();
}

static pin_t first_pin(pin_t pin, uint8_t changed) {
    while (!(changed & 1)) {
        ++pin;
        changed >>= 1;
    }
    return pin;
}

static pin_t changed_pin(void) {
    uint8_t changed = (P4 ^ baseline[4]) & armed[4];
    if (changed) return first_pin(0x40, changed);
    changed = (P5 ^ baseline[5]) & armed[5];
    if (changed) return first_pin(0x50, changed);
    changed = (P7 ^ baseline[7]) & armed[7];
    if (changed) return first_pin(0x70, changed);
    return NO_PIN;
}

#ifdef SH68F90_USB_WAKE_PIN
static pin_t power_down(uint8_t mask) {
    arm_int4(mask);
    // Catch a change during clock shutdown, including a mode switch edge.
    pin_t pin = changed_pin();
    if (pin == NO_PIN) {
        IEN1 = 1; // USB attach/reset/resume
        IEN0 = 2; // INT4
        halt_cpu(POWER_DOWN);
        uint8_t flags = int4_flags & mask;
        if (flags & 3)
            pin = first_pin(0x70, flags & 3);
        else if (flags & 12)
            pin = first_pin(0x40, flags & 12);
        else if (flags & 0x30)
            pin = first_pin(0x72, flags >> 4);
        else if (flags & 0xc0)
            pin = first_pin(0x53, flags >> 6);
        else
            pin = SH68F90_USB_WAKE_PIN;
    }
    IENC = 0;
    EXF1 = 0;
    return pin;
}
#endif

pin_t platform_low_power_stop(void) {
    pin_t pin = NO_PIN;
    if ((armed[4] | armed[5] | armed[7]) && !sh68f90_usb_active()) {
        uint8_t mask = 0;
#ifdef SH68F90_USB_WAKE_PIN
        mask = int4_mask();
#endif
        RSTSTAT = 0;
        T2CON   = 0;
        sh68f90_usb_standby(mask != 0);
        CLKCON &= ~0x04;
        PLLCON &= ~0x01;
        PLLCON &= ~0x02;
        CLKCON &= ~0x08;
#ifdef SH68F90_USB_WAKE_PIN
        if (mask) {
            pin = power_down(mask);
        } else
#endif
        {
            // OFF without a matrix and boards without USB wake use the RC.
            do {
                RSTSTAT = 0;
                pin     = changed_pin();
            } while (pin == NO_PIN);
        }

        // Sink87G 2101 warm oscillator and PLL waits at 0x5fc0.
        RSTSTAT = 0;
        CLKCON  = 0x08;
        sh68f90_delay_iterations(5);
        PLLCON = 0x02;
        sh68f90_delay_iterations(33);
        RSTSTAT = 0;
        PLLCON  = 0x03;
        CLKCON  = 0x0c;
        sh68f90_delay_iterations(5);
        T2CON = 0x04;
        sh68f90_usb_resume();
    }
    disarm();
    return pin;
}
#endif
