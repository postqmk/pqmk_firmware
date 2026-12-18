// Copyright 2026 doombadroid (@doombadroid)
// SPDX-License-Identifier: GPL-2.0-or-later
// PQMK modified 2026-12-17: lower the kernel tick from 10 kHz to 1 kHz.

#pragma once

#define CH_CFG_ST_FREQUENCY 1000
#define CH_CFG_ST_TIMEDELTA 0
#define CH_CFG_USE_WAITEXIT TRUE

#include_next <chconf.h>
