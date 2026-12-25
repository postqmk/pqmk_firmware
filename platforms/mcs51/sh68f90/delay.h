// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>

// RK87 2149 delay-loop iterations. The duration depends on the active clock.
void sh68f90_delay_iterations(uint16_t count) __using(1) __naked;
