// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define DUCKY_PAGE 0x800u
#define DUCKY_SE_SIZE 0x20000u
#define DUCKY_SG_SIZE 0x40000u
#define DUCKY_RESERVED (31u * DUCKY_PAGE)
#define DUCKY_ROM_LIMIT (DUCKY_SE_SIZE - DUCKY_RESERVED)
#define DUCKY_OLD_AREA 0x20000u

bool ducky_partition_failed(void);

#ifdef ONE3_DATA_FLASH
// SF uses six pages between the DSL1 slots. Replace Ducky's settings
// header with our own so returning to V1.16 forces a factory reset.
#    define DUCKY_EEPROM_OFFSET (9u * DUCKY_PAGE)
#    define DUCKY_OWNER_OFFSET (27u * DUCKY_PAGE)
#    define DUCKY_LEGACY_ID 0x31465343u // CSF1 in SG APROM
bool ducky_script_import_pending(void);
bool ducky_script_import_done(void);
#endif

#ifdef SUPERLUMI_ENABLE
// These offsets also match the bare-metal DSL1 slots on both SF parts.
#    define DUCKY_META_A 8u
#    define DUCKY_DATA_A 15u
#    define DUCKY_META_B 19u
#    define DUCKY_DATA_B 23u

_Static_assert(DUCKY_META_A < DUCKY_DATA_A && DUCKY_DATA_A < DUCKY_META_B && DUCKY_META_B < DUCKY_DATA_B && (DUCKY_DATA_B + 2u) * DUCKY_PAGE <= DUCKY_RESERVED, "Invalid script page layout");

uint32_t ducky_script_base(void);
bool     ducky_script_flash_word(uint32_t addr, uint32_t word);
bool     ducky_script_flash_erase(uint32_t page);
#endif
