// Copyright 2023 Westberry Technology Corp., Ltd
// Copyright 2024 yangzheng20003 (@yangzheng20003)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define RGB_RECORD_SLOTS 3

void rgb_record_init(uint8_t slot);
void rgb_record_write_defaults(void);
void rgb_record_show(uint8_t slot);
bool rgb_record_slot_visible(void);
void rgb_record_toggle_edit(void);
void rgb_record_stop_edit(void);
bool rgb_record_is_editing(void);
void rgb_record_cycle_key(uint8_t row, uint8_t col);
void rgb_record_render(uint8_t led_min, uint8_t led_max);
