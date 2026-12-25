// Copyright 2024 SDK (@sdk66)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "quantum.h"

// Byte zero is the Bluetooth profile. The slot editor owns byte one
// and the presets starting at byte four.
#define KB_CONFIG_OFFSET 0
void rgb_record_write_defaults(void);
