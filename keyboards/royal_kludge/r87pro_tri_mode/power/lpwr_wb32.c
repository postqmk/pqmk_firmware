// Copyright 2024 Su (@isuua)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

// WB32FQ95 stop mode: arm wake-up interrupts on the matrix (and the module's
// UART RX line), stop the MCU, then restore clocks and peripherals.

#include "quantum.h"
#include "linker.h"
#include "lowpower.h"
#include "uart.h"

#if PAL_USE_CALLBACKS != TRUE
#    error PAL_USE_CALLBACKS must be set to TRUE!
#endif

#if !((DIODE_DIRECTION == ROW2COL) || (DIODE_DIRECTION == COL2ROW))
#    error DIODE_DIRECTION must be one of COL2ROW or ROW2COL!
#endif

static const pin_t row_pins[MATRIX_ROWS] = MATRIX_ROW_PINS;
static const pin_t col_pins[MATRIX_COLS] = MATRIX_COL_PINS;

/*
 * Undocumented analog control register at ANCTL + 0x04. Westberry's stop mode
 * sequence caps its low four bits at 8 before stopping and restores the
 * factory value (stored at 0x1FFFF310) afterwards; it is most likely a
 * regulator trim. The vendor code shipped this as raw machine code.
 */
#define WB32_ANCTL_TRIM (*(volatile uint32_t *)(ANCTL_BASE + 0x04))
#define WB32_ANCTL_TRIM_FACTORY (*(const volatile uint8_t *)0x1FFFF310)

static void wb32_anctl_unlock(void) {
    PWR->ANAKEY1 = 0x03;
    PWR->ANAKEY2 = 0x0C;
}

static void wb32_pre_stop_trim(void) {
    wb32_anctl_unlock();
    if ((WB32_ANCTL_TRIM & 0x0F) > 8) {
        WB32_ANCTL_TRIM = 8;
    }
}

static void wb32_post_stop_trim(void) {
    uint32_t trim = WB32_ANCTL_TRIM_FACTORY & 0x0F;

    wb32_anctl_unlock();
    if (WB32_ANCTL_TRIM != trim) {
        WB32_ANCTL_TRIM = trim;
    }
    for (uint8_t i = 0; i < 35; i++) {
        __NOP();
    }
}

void __early_init(void);

__attribute__((weak)) void palcallback_cb(uint8_t line) {}

static void palcallback(void *arg) {
    uint8_t line = (uint32_t)arg & 0xFF;

    if (line == PAL_PAD(UART_RX_PIN)) {
        lpwr_set_sleep_wakeupcd(LPWR_WAKEUP_UART);
    } else {
        lpwr_set_sleep_wakeupcd(LPWR_WAKEUP_MATRIX);
    }

    palcallback_cb(line);

    irqDeinit();
    EXTI->PR = 0xFFFFFFFF;
}

static void pal_events_init(void) {
    for (uint8_t i = 0; i < 16; i++) {
        _pal_events[i].cb  = palcallback;
        _pal_events[i].arg = (void *)(uint32_t)i;
    }
}

__attribute__((weak)) void lpwr_exti_init_hook(void) {}

void lpwr_exti_init(void) {
    pal_events_init();

    // Drive the outputs low and wake on any input going low, i.e. any key.
#if DIODE_DIRECTION == ROW2COL
    for (uint8_t i = 0; i < ARRAY_SIZE(col_pins); i++) {
        if (col_pins[i] != NO_PIN) {
            gpio_set_pin_output_open_drain(col_pins[i]);
            gpio_write_pin_low(col_pins[i]);
        }
    }

    for (uint8_t i = 0; i < ARRAY_SIZE(row_pins); i++) {
        if (row_pins[i] != NO_PIN) {
            gpio_set_pin_input_high(row_pins[i]);
            waitInputPinDelay();
            palEnableLineEvent(row_pins[i], PAL_EVENT_MODE_FALLING_EDGE);
        }
    }
#elif DIODE_DIRECTION == COL2ROW
    for (uint8_t i = 0; i < ARRAY_SIZE(row_pins); i++) {
        if (row_pins[i] != NO_PIN) {
            gpio_set_pin_output_open_drain(row_pins[i]);
            gpio_write_pin_low(row_pins[i]);
        }
    }

    for (uint8_t i = 0; i < ARRAY_SIZE(col_pins); i++) {
        if (col_pins[i] != NO_PIN) {
            gpio_set_pin_input_high(col_pins[i]);
            waitInputPinDelay();
            palEnableLineEvent(col_pins[i], PAL_EVENT_MODE_FALLING_EDGE);
        }
    }
#endif

    gpio_set_pin_input(UART_RX_PIN);
    waitInputPinDelay();
    palEnableLineEvent(UART_RX_PIN, PAL_EVENT_MODE_BOTH_EDGES);

    lpwr_exti_init_hook();

    irqInit();
}

void lpwr_clock_enable(void) {
    __early_init();

    wb32_anctl_unlock();
    ANCTL->USBPCR &= ~(ANCTL_USBPCR_DMSTEN | ANCTL_USBPCR_DPSTEN);
    PWR->ANAKEY1 = 0x00;
    PWR->ANAKEY2 = 0x00;

    // SFM, USB and USB FIFO clocks.
    RCC->AHBENR1 |= RCC_AHBENR1_CRCSFMEN;
    RCC->AHBENR1 |= RCC_AHBENR1_USBEN;
    RCC->USBFIFOCLKSRC = RCC_USBFIFOCLKSRC_USBCLK;
    RCC->USBFIFOCLKENR = RCC_USBFIFOCLKENR_CLKEN;

    // USB clock prescaler, as configured in mcuconf.h.
    RCC->USBCLKENR = RCC_USBCLKENR_CLKEN;
    RCC->USBPRE    = RCC_USBPRE_SRCEN;
#if (WB32_USBPRE == WB32_USBPRE_DIV1P5)
    RCC->USBPRE |= RCC_USBPRE_RATIO_1_5;
    RCC->USBPRE |= RCC_USBPRE_DIVEN;
#elif (WB32_USBPRE == WB32_USBPRE_DIV2)
    RCC->USBPRE |= RCC_USBPRE_RATIO_2;
    RCC->USBPRE |= RCC_USBPRE_DIVEN;
#elif (WB32_USBPRE == WB32_USBPRE_DIV3)
    RCC->USBPRE |= RCC_USBPRE_RATIO_3;
    RCC->USBPRE |= RCC_USBPRE_DIVEN;
#endif

    rccEnableEXTI();

#if WB32_SERIAL_USE_UART1
    rccEnableUART1();
#endif
#if WB32_SERIAL_USE_UART2
    rccEnableUART2();
#endif
#if WB32_SERIAL_USE_UART3
    rccEnableUART3();
#endif
#if WB32_SPI_USE_QSPI
    rccEnableQSPI();
#endif
#if WB32_SPI_USE_SPIM2
    rccEnableSPIM2();
#endif
#if WB32_I2C_USE_I2C1
    rccEnableI2C1();
#endif
#if WB32_I2C_USE_I2C2
    rccEnableI2C2();
#endif

    palSetLineMode(UART_RX_PIN, PAL_MODE_ALTERNATE(UART_RX_PAL_MODE) | PAL_OUTPUT_TYPE_PUSHPULL | PAL_OUTPUT_SPEED_HIGHEST);
}

void mcu_stop_mode(void) {
    SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;

    // Pending interrupts would keep the chip from entering stop mode.
    EXTI->PR = 0x7FFFF;
    for (uint8_t i = 0; i < ARRAY_SIZE(NVIC->ICPR); i++) {
        NVIC->ICPR[i] = NVIC->ISPR[i];
    }
    SCB->ICSR |= SCB_ICSR_PENDSTCLR_Msk;

    // Clear all bits except DBP and FCLKSD, then select stop mode LP4 with the
    // 32 kHz oscillator kept on.
    PWR->CR0 &= 0x09U;
    PWR->CR0 |= 0x3B004U;
    PWR->CFGR = 0x3B3;

    wb32_pre_stop_trim();

    SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;
    __WFI();

    wb32_post_stop_trim();

    SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk;
    SysTick->CTRL |= SysTick_CTRL_ENABLE_Msk;
}
