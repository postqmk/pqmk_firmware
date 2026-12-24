// SPDX-License-Identifier: GPL-2.0-or-later
// Private to lighting.c. SPI0 cannot assert PC2 on just clock 48 of each pixel.
// Instead drive PC0/2/3 together from one byte stream, leaving PC1 on PWM.
#pragma once
#include "nuc126_pdma.h"

#define LED_PINS 0x0du
static volatile bool transferring;
static bool          waited;

// Each bit has a low setup phase and a rising sample edge. A nibble
// table needs 128 bytes of flash for all 16 four-bit patterns.
typedef struct {
    uint32_t pair[4];
} clocks_t;
#define BIT_PAIR(n, s) (0x0100u | ((((n) >> (s)) & 1u) * 0x0808u))
#define TWO_BITS(n, s) (BIT_PAIR(n, s) | (BIT_PAIR(n, (s) - 1) << 16))
#define NIBBLE(n) {TWO_BITS(n, 3), TWO_BITS(n, 1)}
#define GROUP(n) NIBBLE(n), NIBBLE(n + 1), NIBBLE(n + 2), NIBBLE(n + 3)
static const uint32_t clocks[16][2] = {GROUP(0), GROUP(4), GROUP(8), GROUP(12)};
#undef GROUP
#undef NIBBLE
#undef TWO_BITS
#undef BIT_PAIR

static struct {
    struct {
        clocks_t bytes[6];
        uint32_t hold;
    } pixel[MATRIX_COLS];
    uint8_t tail[12];
} waveform;
_Static_assert(sizeof(waveform) == 100 * MATRIX_COLS + 12, "Unexpected LED waveform padding");

// Match each stock serial stream. The SF repeats bit 7 on the latch clock.
static inline bool last_bit(uint8_t red) {
    return red & (MATRIX_COLS == 15 ? 0x80 : 1);
}

// Repeat the eight data bits to fill the driver's 16-bit PWM word.
static inline __attribute__((always_inline)) void encode_channel(clocks_t *out, uint8_t value) {
    const uint32_t *hi = clocks[value >> 4];
    const uint32_t *lo = clocks[value & 15];
    out[0].pair[0] = out[1].pair[0] = hi[0];
    out[0].pair[1] = out[1].pair[1] = hi[1];
    out[0].pair[2] = out[1].pair[2] = lo[0];
    out[0].pair[3] = out[1].pair[3] = lo[1];
}

static void encode_row(const rgb_t *line) {
    for (unsigned c = 0; c < MATRIX_COLS; ++c) {
        clocks_t *out = waveform.pixel[c].bytes;
        encode_channel(&out[0], line[c].b);
        encode_channel(&out[2], line[c].g);
        encode_channel(&out[4], line[c].r);
        // Final red bit, with latch high for that clock.
        out[5].pair[3] = (out[5].pair[3] & 0xffffu) | (last_bit(line[c].r) ? 0x0d0c0000u : 0x05040000u);
        // Lower CLK before releasing the latch. Hold DATA through both.
        waveform.pixel[c].hold = last_bit(line[c].r) ? 0x0808080cu : 4u;
    }
    // Two low-latch and three high-latch clocks, retaining the final data
    // level. End with clock and latch low, DATA high as a write check.
    uint8_t d = last_bit(line[MATRIX_COLS - 1].r) ? 8 : 0;
    for (unsigned i = 0; i < 5; ++i) {
        waveform.tail[2 * i]     = d | (i < 2 ? 0 : 4);
        waveform.tail[2 * i + 1] = waveform.tail[2 * i] | 1;
    }
    waveform.tail[10] = d | 4;
    waveform.tail[11] = 8;
}

// The LED driver owns the controller. Only channel zero is enabled.
// Called with protected registers unlocked and row outputs disabled.
static void pdma_init(void) {
    CLK->AHBCLK |= CLK_AHBCLK_PDMACKEN_Msk;
    SYS->IPRST0 |= SYS_IPRST0_PDMARST_Msk;
    SYS->IPRST0 &= ~SYS_IPRST0_PDMARST_Msk;
    PC->DATMSK      = 0xffffu & ~LED_PINS; // Does not affect individual PDIO writes.
    nuc126PdmaEnable(0);
    nvicEnableVector(PDMA_IRQn, 3);
}

static void pdma_stop(void) {
    nvicDisableVector(PDMA_IRQn);
    nuc126PdmaStop(0);
    transferring = false;
}

static bool pdma_start(void) {
    palClearLine(C3);
    waited       = false;
    transferring = true;
    return nuc126PdmaSend(0, &waveform, &PC->DOUT, sizeof(waveform));
}
