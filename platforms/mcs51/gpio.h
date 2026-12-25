// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
#include <stdbool.h>
typedef uint8_t pin_t;
void            gpio_write_pin_high(pin_t pin);
void            gpio_write_pin_low(pin_t pin);
bool            gpio_read_pin(pin_t pin);
#define gpio_set_pin_input_high(pin) gpio_write_pin_high(pin)
#define gpio_set_pin_output(pin) ((void)(pin))
