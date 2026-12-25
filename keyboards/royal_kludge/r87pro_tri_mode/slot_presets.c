// Copyright 2024 yangzheng20003 (@yangzheng20003)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

// Factory presets in the original R87 Pro hue/saturation format.
#include QMK_KEYBOARD_H
#include "rgb_record.h"

#define RK_TKL_SLOT(...) LAYOUT(__VA_ARGS__)
#define RK_EXTRA , 0
#define OFF 0
#define RED 0x00ff
#define GRN 0x55ff
#define BLU 0xaaff

static const uint16_t default_slots[RGB_RECORD_SLOTS][MATRIX_ROWS][MATRIX_COLS] = {
#include "../tkl_slot_presets.inc"
};

void rgb_record_write_defaults(void) {
    STATIC_ASSERT(sizeof(default_slots) + RGB_MATRIX_SLOT_DATA_OFFSET <= EECONFIG_KB_DATA_SIZE, "Slot presets exceed the keyboard datablock");
    eeconfig_update_kb_datablock(default_slots, RGB_MATRIX_SLOT_DATA_OFFSET, sizeof(default_slots));
}
