// SPDX-License-Identifier: GPL-2.0-or-later
// Private to lighting.c. SPI0 cannot assert PC2 on just clock 48 of each pixel.
// Instead drive PC0/2/3 together from one byte stream, leaving PC1 on PWM.
#pragma once
#include "nuc126_pdma.h"

#define LED_PINS 0x0du
static volatile bool transferring;
static bool          waited;

// Each bit has a low setup phase and a rising sample edge. Expand a byte
// at a time from flash. Replicated color bytes need only one lookup.
typedef struct {
    uint32_t pair[4];
} clocks_t;
#define BIT_PAIR(n, s) (0x0100u | ((((n) >> (s)) & 1u) * 0x0808u))
#define TWO_BITS(n, s) (BIT_PAIR(n, s) | (BIT_PAIR(n, (s) - 1) << 16))
#define BYTE_CLOCKS(n)                                                     \
    {                                                                      \
        {                                                                  \
            TWO_BITS(n, 7), TWO_BITS(n, 5), TWO_BITS(n, 3), TWO_BITS(n, 1) \
        }                                                                  \
    }
#define GROUP(n) BYTE_CLOCKS(n), BYTE_CLOCKS(n + 1), BYTE_CLOCKS(n + 2), BYTE_CLOCKS(n + 3)
#define BLOCK(n) GROUP(n), GROUP(n + 4), GROUP(n + 8), GROUP(n + 12)
static const clocks_t clocks[256] = {BLOCK(0), BLOCK(16), BLOCK(32), BLOCK(48), BLOCK(64), BLOCK(80), BLOCK(96), BLOCK(112), BLOCK(128), BLOCK(144), BLOCK(160), BLOCK(176), BLOCK(192), BLOCK(208), BLOCK(224), BLOCK(240)};
#undef BLOCK
#undef GROUP
#undef BYTE_CLOCKS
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

static void encode_row(const rgb_t *line) {
    for (unsigned c = 0; c < MATRIX_COLS; ++c) {
        clocks_t *out = waveform.pixel[c].bytes;
        out[0] = out[1] = clocks[line[c].b];
        out[2] = out[3] = clocks[line[c].g];
        out[4] = out[5] = clocks[line[c].r];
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
