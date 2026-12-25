// SPDX-License-Identifier: GPL-2.0-or-later
#include <8051.h>
#include "timer.h"
#include "gpio.h"
#include "wait.h"

void platform_setup(void) {}
void bootloader_jump(void) {}
void mcu_reset(void) {}

void gpio_write_pin_high(pin_t pin) {
    P1 |= 1u << pin;
}
void gpio_write_pin_low(pin_t pin) {
    P1 &= ~(1u << pin);
}
bool gpio_read_pin(pin_t pin) {
    return P1 & (1u << pin);
}

// The simulation advances one millisecond per main loop, plus explicit waits.
volatile uint32_t timer_count;
void              timer_init(void) {
    timer_count = 0;
}
void timer_clear(void) {
    timer_count = 0;
}
uint16_t timer_read(void) {
    return timer_count;
}
uint32_t timer_read32(void) {
    return timer_count;
}
void wait_ms(uint16_t ms) {
    timer_count += ms;
}
void wait_us(uint16_t us) {
    timer_count += us / 1000;
}
