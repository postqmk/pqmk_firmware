// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>

// Pins use 0x<port><bit>, including INT4 wake sources. GPIO SFRs are
// bit-addressable but the SFR order differs from the port numbering.
__sfr __at(0x80) P0;
__sfr __at(0xe1) P0CR;
__sfr __at(0xe9) P0PCR;
__sfr __at(0x90) P1;
__sfr __at(0xe2) P1CR;
__sfr __at(0xea) P1PCR;
__sfr __at(0x98) P2;
__sfr __at(0xe3) P2CR;
__sfr __at(0xeb) P2PCR;
__sfr __at(0xa0) P3;
__sfr __at(0xe4) P3CR;
__sfr __at(0xec) P3PCR;
__sfr __at(0xb0) P4;
__sfr __at(0xe5) P4CR;
__sfr __at(0xed) P4PCR;
__sfr __at(0x88) P5;
__sfr __at(0xe6) P5CR;
__sfr __at(0xee) P5PCR;
__sfr __at(0xc0) P6;
__sfr __at(0xe7) P6CR;
__sfr __at(0xef) P6PCR;
__sfr __at(0xf8) P7;
__sfr __at(0xd1) P7CR;
__sfr __at(0xd9) P7PCR;

// Use this for fixed pins shared with interrupts. A bit assignment
// never reads the other pins back into the port latch.
#define SH68F90_BIT(name, address) __sbit __at(address) name

__sfr __at(0x8c) DRVCON;
__sfr __at(0xa5) P1DRV;
__sfr __at(0xa6) P2DRV;
__sfr __at(0xbb) P3DRV;
__sfr __at(0x8d) P5DRV;

// The protected write must immediately follow the unlock.
#define P1_UNLOCK 0x05
#define P2_UNLOCK 0x45
#define P3_UNLOCK 0x85
#define P5_UNLOCK 0xc5
#define SH68F90_DRIVE(port, value) \
    do {                            \
        DRVCON = port##_UNLOCK;     \
        port##DRV = (value);        \
        DRVCON = 0;                 \
    } while (0)
