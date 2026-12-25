// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifdef PQP_EEPROM_SHADOW
#    undef EEPROM_SIZE
#    ifdef RGB_MATRIX_SLOT_ENABLE
#        define EEPROM_SIZE (1016 + EECONFIG_KB_DATA_SIZE)
#    else
#        define EEPROM_SIZE 1016
#    endif
#    define DYNAMIC_KEYMAP_LAYER_COUNT 4
#    define CONFIRMATION_ASYNC_FLUSH
#    define CONFIRMATION_KEY 14, 2
#    define CONFIRMATION_WITH 9, 5
#endif
