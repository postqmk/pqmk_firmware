// Copyright 2024 SDK (@sdk66)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "quantum.h"

// Keyboard settings, stored at the start of the keyboard datablock.
typedef struct {
    uint8_t bt_profile; // numbered from 0
    uint8_t record_slot;
    uint8_t reserved[2];
} kb_config_t;

STATIC_ASSERT(sizeof(kb_config_t) == 4, "kb_config_t must match the datablock layout");

#define KB_CONFIG_OFFSET 0
#define RGB_RECORD_OFFSET sizeof(kb_config_t)
