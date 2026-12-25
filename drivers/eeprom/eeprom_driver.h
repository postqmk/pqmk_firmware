/* Copyright 2019 Nick Brassel (tzarc)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include <stdbool.h>
#include "eeprom.h"

void eeprom_driver_init(void);
#ifdef EEPROM_DRIVER_TASK
void eeprom_driver_task(void);
#endif
void eeprom_driver_format(bool erase);
void eeprom_driver_erase(void);

#ifdef EEPROM_WEAR_LEVELING
// Reads come from RAM, even after a failed write. A subsequent write can
// skip identical cached bytes. Only a successful init or erase clears this.
bool eeprom_wear_leveling_failed(void);
#endif

#ifdef EEPROM_SHADOW_ENABLE
// Optional exclusive, foreground-only loan of a contiguous EEPROM range.
// Begin establishes a durable baseline or returns NULL. Normal reads of
// the range keep seeing that baseline until commit succeeds. Commit always
// releases the loan, rolling back on failure. Abort is idempotent.
// Unrelated writes remain live. A conflicting local write revokes the loan
// and synchronously notifies the borrower before applying the local change.
uint8_t *eeprom_shadow_begin(uint16_t offset, uint16_t length);
bool     eeprom_shadow_commit(void);
void     eeprom_shadow_abort(void);
void     eeprom_shadow_revoked(void);
#endif
