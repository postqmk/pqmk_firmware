// Copyright 2023 Westberry Technology Corp., Ltd
// Copyright 2024 yangzheng20003 (@yangzheng20003)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "action.h"

#define RGB_RECORD_SLOTS 3

#ifndef RGB_MATRIX_SLOT_INDEX_OFFSET
#    define RGB_MATRIX_SLOT_INDEX_OFFSET 0
#endif
#ifndef RGB_MATRIX_SLOT_DATA_OFFSET
#    define RGB_MATRIX_SLOT_DATA_OFFSET (RGB_MATRIX_SLOT_INDEX_OFFSET + 1)
#endif

void rgb_record_init(void);
void rgb_record_show(uint8_t slot);
void rgb_record_toggle_edit(void);
void rgb_record_stop_edit(void);
void rgb_record_cycle_key(uint8_t row, uint8_t col);
bool rgb_record_is_editing(void);
void rgb_record_task(void);
void rgb_record_render(uint8_t led_min, uint8_t led_max);
bool rgb_record_pre_process(uint16_t keycode, keyrecord_t *record);
bool rgb_record_process(uint16_t keycode, keyrecord_t *record);
void rgb_record_edit_finished_kb(void);
