// Copyright 2024 Su (@isuua)
// Copyright 2026 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

// WB32 stop mode for low power: arm EXTI wake-ups on the requested pins, stop the MCU, then restore clocks and
// peripherals.

#include <ch.h>
#include <hal.h>
#include "low_power.h"
#include "util.h"

#if PAL_USE_CALLBACKS != TRUE
#    error "Low power on WB32 needs PAL_USE_CALLBACKS set to TRUE in halconf.h"
#endif

/*
 * Undocumented analog control register at ANCTL + 0x04. Westberry's stop mode sequence caps its low four bits at 8
 * before stopping and restores the factory value (stored at 0x1FFFF310) afterwards; it is most likely a regulator
 * trim.
 */
#define WB32_ANCTL_TRIM (*(volatile uint32_t *)(ANCTL_BASE + 0x04))
#define WB32_ANCTL_TRIM_FACTORY (*(const volatile uint8_t *)0x1FFFF310)

#define EXTI_LINES 16

void __early_init(void);

// EXTI lines are shared by all ports: one pin per pad number can be armed.
static pin_t          armed_pins[EXTI_LINES];
static uint8_t        armed_modes[EXTI_LINES];
static uint16_t       armed_mask = 0;
static volatile pin_t woken_pin  = NO_PIN;

static void anctl_unlock(void) {
    PWR->ANAKEY1 = 0x03;
    PWR->ANAKEY2 = 0x0C;
}

static void pre_stop_trim(void) {
    anctl_unlock();
    if ((WB32_ANCTL_TRIM & 0x0F) > 8) {
        WB32_ANCTL_TRIM = 8;
    }
}

static void post_stop_trim(void) {
    uint32_t trim = WB32_ANCTL_TRIM_FACTORY & 0x0F;

    anctl_unlock();
    if (WB32_ANCTL_TRIM != trim) {
        WB32_ANCTL_TRIM = trim;
    }
    for (uint8_t i = 0; i < 35; i++) {
        __NOP();
    }
}

static void wake_callback(void *arg) {
    uint8_t pad = (uint32_t)arg;

    if (woken_pin == NO_PIN) {
        woken_pin = armed_pins[pad];
    }

    irqDeinit();
    EXTI->PR = 0xFFFFFFFF;
}

// The system tick is SysTick when it's periodic, and the timer chosen with WB32_ST_USE_TIMER when it's tickless. It
// pauses while the MCU is stopped: a tick that became due would keep the MCU from stopping.
#if OSAL_ST_MODE == OSAL_ST_MODE_FREERUNNING
static void pause_tick(void) {
    WB32_ST_TIM->CR1 &= ~TIM_CR1_CEN;
}

// Setting the clocks up again switched the timer's clock off; its registers, counter included, are kept.
static void resume_tick(void) {
#    if WB32_ST_USE_TIMER == 2
    rccEnableTIM2();
#    elif WB32_ST_USE_TIMER == 3
    rccEnableTIM3();
#    elif WB32_ST_USE_TIMER == 4
    rccEnableTIM4();
#    endif
    WB32_ST_TIM->CR1 |= TIM_CR1_CEN;
}
#else
static void pause_tick(void) {
    SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;
}

static void resume_tick(void) {
    SysTick->CTRL |= SysTick_CTRL_ENABLE_Msk;
}
#endif

static void mcu_stop(void) {
    // A tick alarm that came due just before the pause stays pending and isn't cleared below: the timer still asserts
    // it. __WFI() then returns at once, the alarm is served after the clocks are back, and the low power core, seeing
    // a wake that no armed pin caused, stops again after LOW_POWER_CHECK_TIME.
    pause_tick();

    // Pending interrupts would keep the chip from entering stop mode.
    EXTI->PR = 0x7FFFF;
    for (uint8_t i = 0; i < ARRAY_SIZE(NVIC->ICPR); i++) {
        NVIC->ICPR[i] = NVIC->ISPR[i];
    }
    SCB->ICSR |= SCB_ICSR_PENDSTCLR_Msk;

    // Clear all bits except DBP and FCLKSD, then select stop mode LP4 with the 32 kHz oscillator kept on.
    PWR->CR0 &= 0x09U;
    PWR->CR0 |= 0x3B004U;
    PWR->CFGR = 0x3B3;

    pre_stop_trim();

    SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;
    __WFI();

    post_stop_trim();

    SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk;
}

static void restore_clocks(void) {
    __early_init();

    anctl_unlock();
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

    resume_tick();
}

bool platform_low_power_stop_supported(void) {
    return true;
}

void platform_low_power_arm(pin_t pin, low_power_edge_t edge) {
    uint8_t pad = PAL_PAD(pin);

    armed_pins[pad]  = pin;
    armed_modes[pad] = edge == LOW_POWER_EDGE_RISING ? PAL_EVENT_MODE_RISING_EDGE : edge == LOW_POWER_EDGE_BOTH ? PAL_EVENT_MODE_BOTH_EDGES : PAL_EVENT_MODE_FALLING_EDGE;
    armed_mask |= 1 << pad;
}

#define MODER_INPUT 0U
#define MODER_ALTERNATE 2U

static uint32_t get_moder(pin_t pin) {
    return (PAL_PORT(pin)->MODER >> (PAL_PAD(pin) * 2)) & 3U;
}

// Changes only the pad's mode bits: CFGMSK keeps the other pads, and the same value in every field keeps the pull,
// speed and alternate function of this one.
static void set_moder(pin_t pin, uint32_t mode) {
    ioportid_t port   = PAL_PORT(pin);
    uint32_t   cfgmsk = port->CFGMSK;
    port->CFGMSK      = ~(1U << PAL_PAD(pin));
    port->MODER       = mode * 0x55555555U;
    port->CFGMSK      = cfgmsk;
}

pin_t platform_low_power_stop(void) {
    uint16_t alternate_mask = 0; // Armed pins switched from their alternate function, such as UART RX, to an input
    woken_pin               = NO_PIN;

    chSysLock();
    for (uint8_t pad = 0; pad < EXTI_LINES; pad++) {
        if (armed_mask & (1 << pad)) {
            if (get_moder(armed_pins[pad]) == MODER_ALTERNATE) {
                set_moder(armed_pins[pad], MODER_INPUT);
                alternate_mask |= 1 << pad;
            }
            palSetLineCallbackI(armed_pins[pad], wake_callback, (void *)(uint32_t)pad);
            palEnableLineEventI(armed_pins[pad], armed_modes[pad]);
        }
    }
    irqInit();
    chSysUnlock();

    chSysDisable();
    // A pin that changed while the others were still being armed has had its interrupt already, and that switched
    // the wake-up interrupts off again: stopping now would have nothing left to end it.
    if (woken_pin == NO_PIN) {
        mcu_stop();
        restore_clocks();
    }
    chSysEnable(); // The wake-up interrupt runs here.

    chSysLock();
    for (uint8_t pad = 0; pad < EXTI_LINES; pad++) {
        if (armed_mask & (1 << pad)) {
            palDisableLineEventI(armed_pins[pad]);
            if (alternate_mask & (1 << pad)) {
                set_moder(armed_pins[pad], MODER_ALTERNATE);
            }
        }
    }
    chSysUnlock();
    armed_mask = 0;

    return woken_pin;
}
