// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
void wait_ms(uint16_t ms);
void wait_us(uint16_t us);
#define waitInputPinDelay() wait_us(1)
