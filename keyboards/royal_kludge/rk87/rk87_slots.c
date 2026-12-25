// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef RGB_MATRIX_SLOT_ENABLE
#    include QMK_KEYBOARD_H
#    include "rgb_record.h"

// The 87 LEDs follow LAYOUT_tkl_ansi order. These are palette indices.
#    define RK_TKL_SLOT(...) {__VA_ARGS__}
#    define RK_EXTRA
#    define OFF 0
#    define RED 1
#    define GRN 2
#    define BLU 3

// Initialize the selector, patterns, radio fingerprint and padding together.
static const struct {
    uint8_t selected;
    uint8_t slots[RGB_RECORD_SLOTS][RGB_MATRIX_LED_COUNT];
    uint8_t reserved[2];
    uint8_t radio[4];
    uint8_t padding[4];
} defaults = {
    .slots = {
#    include "../tkl_slot_presets.inc"
    },
};

void eeconfig_init_kb_datablock(void) {
    STATIC_ASSERT(RGB_MATRIX_SLOT_INDEX_OFFSET == 0 && RGB_MATRIX_SLOT_DATA_OFFSET == 1, "Slot offsets must match the factory settings");
    STATIC_ASSERT(sizeof(defaults) == EECONFIG_KB_DATA_SIZE, "Factory settings must fill the keyboard datablock");
    STATIC_ASSERT(offsetof(typeof(defaults), radio) == BK3632_NAME_EECONFIG_OFFSET, "Radio fingerprint must follow lighting slots");
    eeconfig_update_kb_datablock(&defaults, 0, sizeof(defaults));
}
#endif
