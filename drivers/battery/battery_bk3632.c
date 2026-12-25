// SPDX-License-Identifier: GPL-2.0-or-later
#include "battery_driver.h"
#include "bk3632.h"

void battery_driver_init(void) {}

uint8_t battery_driver_sample_percent(void) {
    uint8_t percent;
    return bk3632_battery_percent(&percent) ? percent : BATTERY_PERCENT_UNKNOWN;
}
