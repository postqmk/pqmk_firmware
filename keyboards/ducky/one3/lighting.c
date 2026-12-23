// SPDX-License-Identifier: GPL-2.0-or-later
// One 3, NUC1261. Register offsets from the NUC1261 BSP.
// TMR1 starts one row per millisecond at lower priority than USB.
// PDMA finishes the row in a separate interrupt.
#include QMK_KEYBOARD_H
#ifdef RGB_MATRIX_ENABLE

#    include "usb_device_state.h"
#    include "atomic_util.h"

#    include "led_map.h"
#    include "pdio.h"
#    include "rgb.h"
#    include "rgb_pdma.h"

_Static_assert(sizeof(led_hw) == RGB_MATRIX_LED_COUNT, "Wrong LED map");
static const pin_t rows[] = ONE3_LED_ROWS;
_Static_assert(ARRAY_SIZE(rows) == MATRIX_ROWS, "Unknown LED row wiring");
static rgb_t colors[RGB_MATRIX_LED_COUNT];
// Replicate bytes to 16-bit PWM during encoding to save SRAM.
static rgb_t            frame[2][MATRIX_ROWS][MATRIX_COLS];
static volatile uint8_t lit[2]; // One bit per physical row per buffer.
static volatile uint8_t front;
static volatile bool    pending, initialized;
static bool             running;
static uint8_t          row;

#    ifdef CONFIRMATION_ASYNC_FLUSH
#        include "confirmation/confirmation.h"
// Only the foreground calls the confirmation engine. A queued frame
// counts once every row has had a display slot, including dark rows.
static volatile bool displayed;
static bool          queued;

void ducky_rgb_confirm(void) {
    if (!initialized) {
        confirmation_lighting_off();
    } else if (queued && !pending && displayed) {
        queued = false;
        confirmation_flushed();
    }
}
#    endif

#    ifdef ONE3_INDICATOR_COUNT
// Sparse effects retain colors[] across frames. Keep the non-black lock
// and status LEDs separate so switching one off reveals the original pixel.
static struct {
    uint8_t index;
    rgb_t   color;
} indicators[ONE3_INDICATOR_COUNT];
static uint8_t indicator_count;

void ducky_rgb_indicator(uint8_t index, uint8_t r, uint8_t g, uint8_t b) {
    if (index >= RGB_MATRIX_LED_COUNT || indicator_count >= ARRAY_SIZE(indicators)) return;
    indicators[indicator_count].index = index;
    indicators[indicator_count].color = (rgb_t){r, g, b};
    ++indicator_count;
}
#    endif

static void set_color(int index, uint8_t r, uint8_t g, uint8_t b) {
    if ((unsigned)index < RGB_MATRIX_LED_COUNT) colors[index] = (rgb_t){r, g, b};
}

static void set_all(uint8_t r, uint8_t g, uint8_t b) {
    for (unsigned i = 0; i < RGB_MATRIX_LED_COUNT; ++i)
        set_color(i, r, g, b);
}

static void flush(void) {
#    ifdef ONE3_INDICATOR_COUNT
    // Discard the overlays even if this frame misses its refresh slot.
    uint8_t count   = indicator_count;
    indicator_count = 0;
#    endif
#    ifdef CONFIRMATION_ASYNC_FLUSH
    // Leave the in-flight prompt intact until all its rows have run.
    if (queued) {
        ducky_rgb_confirm();
        if (queued) return;
    }
#    endif
    if (!initialized || pending) return;
    unsigned back = front ^ 1;
    uint8_t  mask = 0;
    for (unsigned i = 0; i < RGB_MATRIX_LED_COUNT; ++i) {
        unsigned r = led_hw[i] >> 4, c = led_hw[i] & 15;
        rgb_t    rgb      = colors[i];
        frame[back][r][c] = rgb;
        if (rgb.r | rgb.g | rgb.b) mask |= 1u << r;
    }
#    if MATRIX_ROWS == 5
    for (unsigned c = 3; c <= 7; ++c)
        frame[back][4][c] = colors[60];
#    else
    led_t host    = host_keyboard_led_state();
    bool  locks[] = {host.num_lock, host.caps_lock, host.scroll_lock, keymap_config.no_gui};
    for (unsigned i = 0; i < 4; ++i) {
        uint8_t v             = locks[i] ? 255 : 0;
        frame[back][7][4 + i] = (rgb_t){v, v, v};
        if (v) mask |= 0x80;
    }
#    endif
#    ifdef ONE3_INDICATOR_COUNT
    for (unsigned i = 0; i < count; ++i) {
        uint8_t pos                     = led_hw[indicators[i].index];
        frame[back][pos >> 4][pos & 15] = indicators[i].color;
        mask |= 1u << (pos >> 4);
    }
#    endif
    // Publish only at the next row-zero boundary. When dark, only a new
    // non-black frame (including an indicator) needs to restart TMR1.
    if (!mask && !lit[front]) return;
    lit[back] = mask;
    __DMB();
    pending = true;
#    ifdef CONFIRMATION_ASYNC_FLUSH
    queued = confirmation_queued();
#    endif
    if (mask && !(TIMER1->CTL & TIMER_CTL_CNTEN_Msk)) TIMER1->CTL |= TIMER_CTL_CNTEN_Msk;
}

static void init(void) {
    output(C7, true); // Stock shutdown level
    for (unsigned i = 0; i < MATRIX_ROWS; ++i)
        output(rows[i], false);
    output(E8, true);
    output(F4, false);
    output(C0, false);
    output(C1, false);
    output(C2, false);
    output(C3, false);
    palSetLineMode(C4, PAL_MODE_INPUT);
    UNLOCKREG();
    CLK->CLKSEL1 |= CLK_CLKSEL1_PWM0SEL_Msk; // PWM0 from PCLK0
    pdma_init();
    // TMR1 from 48 MHz PCLK0, 1 ms slots independent of kernel timing.
    CLK->CLKSEL1 = (CLK->CLKSEL1 & ~CLK_CLKSEL1_TMR1SEL_Msk) | (2u << CLK_CLKSEL1_TMR1SEL_Pos);
    CLK->APBCLK0 |= CLK_APBCLK0_PWM0CKEN_Msk | CLK_APBCLK0_TMR1CKEN_Msk;
    SYS->IPRST1 |= SYS_IPRST1_PWM0RST_Msk | SYS_IPRST1_TMR1RST_Msk;
    SYS->IPRST1 &= ~(SYS_IPRST1_PWM0RST_Msk | SYS_IPRST1_TMR1RST_Msk);
    LOCKREG();

    // PWM0 CH1 on PC1. Match the 2 MHz narrow pulse in stock V1.16.
    PWM0->CTL1      = 0;
    PWM0->CLKPSC0_1 = 0;
    PWM0->PERIOD[1] = 23;
    PWM0->CMPDAT[1] = 1;
    PWM0->WGCTL0    = 8;
    PWM0->WGCTL1    = 4;
    PWM0->POEN      = 2;
    PWM0->CNTEN     = 2;
    TIMER1->CTL     = (1u << TIMER_CTL_OPMODE_Pos) | TIMER_CTL_INTEN_Msk;
    TIMER1->CMP     = NUC126_HCLK / 1000u;
    TIMER1->INTSTS  = TIMER_INTSTS_TIF_Msk;
    nvicEnableVector(TMR1_IRQn, 3);
    initialized = true;
}

static void blank(void) {
    palSetLine(C7);
    for (unsigned i = 0; i < MATRIX_ROWS; ++i)
        palClearLine(rows[i]);
    SYS->GPC_MFPL &= ~0xfffffu;
    row     = 0;
    running = false;
}

static inline void advance_row(void) {
    if (++row == MATRIX_ROWS) {
        row = 0;
#    ifdef CONFIRMATION_ASYNC_FLUSH
        displayed = true;
#    endif
    }
}

static void finish_row(void) {
    // USB may have preempted the transfer to suspend or reset.
    if (usb_device_state_get_configure_state() == USB_DEVICE_STATE_CONFIGURED) {
        palClearLine(C7);
        palSetLine(rows[row]);
        advance_row();
    } else
        blank();
}

static void pdma_fault(void) {
    TIMER1->CTL &= ~TIMER_CTL_CNTEN_Msk;
    blank();
    pdma_stop();
    initialized = false;
}

PORT_FAST_IRQ_HANDLER(NUC126_PDMA_HANDLER) {
    nuc126_pdma_status_t status = nuc126PdmaStatus(0);
    if (!initialized || !transferring) return;
    if (status != NUC126_PDMA_COMPLETE) return pdma_fault();
    if ((PC->DOUT & LED_PINS) != 8) return pdma_fault();
    transferring = false;
    finish_row();
}

static volatile bool saving;
bool                 ducky_rgb_pause_storage(bool frame_boundary) {
    ATOMIC_BLOCK_RESTORESTATE {
        if (transferring || saving || (frame_boundary && row)) return false;
        saving = true;
        if (initialized && running) blank();
    }
    return true;
}

void ducky_rgb_resume_storage(void) {
    saving = false;
}

// Neither IRQ calls the scheduler. USB has higher priority.
PORT_FAST_IRQ_HANDLER(NUC126_TIM2_HANDLER) {
    TIMER1->INTSTS = TIMER_INTSTS_TIF_Msk;
    if (!initialized || saving) return;

    // Never overwrite the DMA source or wait for a stalled peripheral.
    if (transferring) {
        // Both IRQs may be pending together. Give completion one
        // turn before declaring a stall. All rows are already deselected.
        if (waited) pdma_fault();
        waited = true;
        return;
    }
    if (usb_device_state_get_configure_state() != USB_DEVICE_STATE_CONFIGURED) {
        if (running) blank();
        return;
    }
    // Consume a new frame at row zero even while blanked, so a single
    // illuminated indicator can restart refresh without changing RGB mode.
    if (!row && pending) {
        front ^= 1;
#    ifdef CONFIRMATION_ASYNC_FLUSH
        displayed = !lit[front]; // A blank frame shuts down refresh below.
#    endif
        pending = false;
    }
    if (!lit[front]) {
        TIMER1->CTL &= ~TIMER_CTL_CNTEN_Msk;
        if (running) blank();
        return;
    }
    if (!running) {
        SYS->GPC_MFPL = (SYS->GPC_MFPL & ~0xfffffu) | 0x60u;
        running       = true;
    }
    const rgb_t *line = frame[front][row];
    if ((PC->DATMSK & 255u) != (255u & ~LED_PINS)) return pdma_fault();
    palClearLine(rows[row ? row - 1 : MATRIX_ROWS - 1]);
    // Leave all outputs deselected for this entire 1 ms slot. Compressing
    // the cycle would increase the duty cycle of the remaining LEDs.
    if (!(lit[front] & (1u << row))) {
        advance_row();
        return;
    }
    encode_row(line);
    if (!pdma_start()) pdma_fault();
}

bool shutdown_kb(bool jump_to_bootloader) {
    ATOMIC_BLOCK_RESTORESTATE {
        if (initialized) {
            blank();
            TIMER1->CTL &= ~TIMER_CTL_CNTEN_Msk;
            pdma_stop();
        }
        initialized = false;
    }
    return shutdown_user(jump_to_bootloader);
}

const rgb_matrix_driver_t rgb_matrix_driver = {
    .init          = init,
    .set_color     = set_color,
    .set_color_all = set_all,
    .flush         = flush,
};
#endif
