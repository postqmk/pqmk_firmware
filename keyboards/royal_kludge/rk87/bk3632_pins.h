// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "sh68f90/ports.h"
#include "sh68f90/delay.h"

// The two boards share all signals except chip select.
SH68F90_BIT(radio_wake, 0x82);
SH68F90_BIT(radio_miso, 0x83);
SH68F90_BIT(radio_mosi, 0x84);
SH68F90_BIT(radio_ack, 0xb1);
SH68F90_BIT(radio_cs, RK87_CS_BIT);
SH68F90_BIT(radio_clock, 0xb7);

#define BK_CLOCK(high) (radio_clock = (high))
#define BK_DATA(high) (radio_mosi = (high))
#define BK_CS(high) (radio_cs = (high))
#define BK_WAKE(high) (radio_wake = (high))
#define BK_ACK() radio_ack
#define BK_INPUT() radio_miso

// Timings on these boards are in stock delay-loop iterations.
#define BK_DELAY(count) sh68f90_delay_iterations(count)

static void release_pins(void) {
    P0CR &= ~0x14;
    P4CR &= ~0x80;
    RK87_CS_CR &= ~RK87_CS_MASK;
}

static void init_pins(void) {
    release_pins();
    P0CR &= ~0x08;
    P4CR &= ~0x02;
    radio_wake  = 1;
    radio_mosi  = 1;
    radio_cs    = 1;
    radio_clock = 1;
}

static void drive_pins(void) {
    // Allow the outputs to settle before WAKE.
    P4CR |= 0x80;
    P0CR |= 0x10;
    P0CR |= 0x04;
    RK87_CS_CR |= RK87_CS_MASK;
    BK_DELAY(1);
}

// Both boards leave MOSI high impedance throughout the reply.
#define BK_SELECT_READ() select_status_read()
static void select_status_read(void) {
    P0CR |= 0x04;
    P4CR |= 0x80;
    RK87_CS_CR |= RK87_CS_MASK;
    BK_DELAY(223);
    BK_WAKE(false);
    BK_CS(false);
    BK_DELAY(3);
}
