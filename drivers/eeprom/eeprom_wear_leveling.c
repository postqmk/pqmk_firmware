// Copyright 2022 Nick Brassel (@tzarc)
// SPDX-License-Identifier: GPL-2.0-or-later
#include <stdint.h>
#include <string.h>

#include "eeprom_driver.h"
#include "wear_leveling.h"

static bool failed;

bool eeprom_wear_leveling_failed(void) {
    return failed;
}

void eeprom_driver_init(void) {
    failed = wear_leveling_init() == WEAR_LEVELING_FAILED;
}

void eeprom_driver_format(bool erase) {
    /* wear leveling requires the write log data structures to be erased before use. */
    (void)erase;
    eeprom_driver_erase();
}

void eeprom_driver_erase(void) {
    failed = wear_leveling_erase() == WEAR_LEVELING_FAILED;
}

void eeprom_read_block(void *buf, const void *addr, size_t len) {
    wear_leveling_read((uintptr_t)addr, buf, len);
}

void eeprom_write_block(const void *buf, void *addr, size_t len) {
    if (wear_leveling_write((uintptr_t)addr, buf, len) == WEAR_LEVELING_FAILED) failed = true;
}
