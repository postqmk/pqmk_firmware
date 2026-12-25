// SPDX-License-Identifier: GPL-2.0-or-later
// SH68F90 main flash, each EEPROM snapshot occupies one, two or four 512-byte sectors.
// See SH68F90 sections 7.3 and 7.4. Never reprogram a byte without erasing.
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "eeprom_sh68f90.h"
#ifndef SH68F90_EEPROM_TEST
#    include "eeprom_driver.h"
#    include "nvm_eeprom_eeconfig_internal.h"
#    include "timer.h"
#endif

// Normal links stop at 0xc000. Simulator training images can reach BASE.
// Keep the final application sector for the boot marker and 0xf000..0xffff for ISP.
enum {
    BASE = 0xce00, END = 0xee00, SECTOR = 512,
    // Retain the single-sector record format on small boards. Large
    // records encode their length in eight-byte units in the same header.
    FORMAT = EEPROM_SIZE <= 255 ? 1 : EEPROM_SIZE <= 1016 ? 2 : 4,
    LENGTH = FORMAT == 1 ? EEPROM_SIZE : EEPROM_SIZE / 8,
    STRIDE = FORMAT * SECTOR,
    HEADER = 4, CRC_AT = HEADER + EEPROM_SIZE, COMMIT = CRC_AT + 2,
    SAVE_DELAY_MS = 500,
};
typedef char sh68f90_eeprom_fits[(EECONFIG_SIZE <= EEPROM_SIZE && (FORMAT == 1 || EEPROM_SIZE % 8 == 0) && COMMIT < STRIDE) ? 1 : -1];

#ifndef SH68F90_EEPROM_TEST
__sfr __at(0xa7) FLASHCON;
__sfr __at(0xb1) RSTSTAT;
__sfr __at(0xf7) XPAGE;
__sfr __at(0xfb) IB_OFFSET;
__sfr __at(0xfc) IB_DATA;
__sfr __at(0xf2) IB_CON1;
__sfr __at(0xf3) IB_CON2;
__sfr __at(0xf4) IB_CON3;
__sfr __at(0xf5) IB_CON4;
__sfr __at(0xf6) IB_CON5;

static uint8_t flash_byte(uint16_t address) {
    return *(const volatile __code uint8_t *)address;
}

static void flash_command(uint16_t address, uint8_t command, uint8_t data) {
    if (address < BASE || address >= END) return;
    __critical {
        RSTSTAT   = 0;
        FLASHCON  = 0;
        XPAGE     = address >> 8;
        IB_OFFSET = address;
        IB_DATA   = data;
        IB_CON1   = command;
        IB_CON2   = 5;
        IB_CON3   = 10;
        IB_CON4   = 9;
        IB_CON5   = 6;
        // The CPU stalls for the operation after these four instructions.
        __asm
            nop
            nop
            nop
            nop
        __endasm;
        IB_CON1 = 0;
        IB_CON2 = 0;
        IB_CON3 = 0;
        IB_CON4 = 0;
        IB_CON5 = 0;
        XPAGE   = 0;
    }
}
#endif

// Format, payload size, little-endian generation, payload, CRC-16/CCITT
// and a final commit byte. Only the payload is exposed to PQMK.
static uint8_t  record[COMMIT + 1];
static uint16_t current;
static uint16_t generation;
static bool     dirty;
static uint16_t changed;

#ifdef EEPROM_SHADOW_ENABLE
static uint16_t first, past; // half-open payload range, past == 0 when idle

void eeprom_shadow_abort(void) {
    for (uint16_t i = first; i < past; ++i) record[HEADER + i] = flash_byte(current + HEADER + i);
    past = 0;
}

static void revoke(void) {
    if (!past) return;
    eeprom_shadow_abort();
    eeprom_shadow_revoked();
}
#endif

static uint16_t checksum(void) {
    uint16_t crc = 0xffff;
    for (uint16_t i = 0; i < CRC_AT; ++i) {
        crc ^= (uint16_t)record[i] << 8;
        for (uint8_t bit = 0; bit < 8; ++bit)
            crc = (crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0);
    }
    return crc;
}

static void load_record(uint16_t base) {
    for (uint16_t i = 0; i <= COMMIT; ++i)
        record[i] = flash_byte(base + i);
}

void eeprom_driver_init(void) {
#ifdef EEPROM_SHADOW_ENABLE
    past = 0;
#endif
    dirty = false;
    current = generation = 0;
    // Scan backwards across the ring, allowing rollover. Only read
    // and checksum candidates newer than our last verified snapshot.
    for (uint16_t base = END - STRIDE; base >= BASE; base -= STRIDE) {
        if (flash_byte(base + COMMIT) != 0xa5 || flash_byte(base) != FORMAT || flash_byte(base + 1) != LENGTH) continue;
        uint16_t seq = flash_byte(base + 2) | ((uint16_t)flash_byte(base + 3) << 8);
        if (current && (int16_t)(seq - generation) <= 0) continue;
        load_record(base);
        if (checksum() != (record[CRC_AT] | ((uint16_t)record[CRC_AT + 1] << 8))) continue;
        generation = seq;
        current    = base;
    }
    if (current)
        load_record(current); // A later candidate may have failed verification.
    else
        memset(record, 0, sizeof(record));
}

static bool save(uint16_t base) {
    for (uint16_t i = 0; i < STRIDE; i += SECTOR) flash_command(base + i, 0xe6, 0);
    uint8_t blank = flash_byte(base);
    if (blank != 0 && blank != 0xff) return false;
    for (uint16_t i = 0; i < STRIDE; ++i)
        if (flash_byte(base + i) != blank) return false;

    // Verify every byte before making the snapshot visible on restart.
    for (uint16_t i = 0; i <= COMMIT; ++i) {
        if (record[i] == blank) continue;
        flash_command(base + i, 0x6e, record[i]);
        if (flash_byte(base + i) != record[i]) return false;
    }
    return true;
}

#ifndef SH68F90_EEPROM_TEST
__attribute__((weak)) void sh68f90_eeprom_before_write(void) {}
#endif

static bool publish(void) {
    if (current) {
        uint16_t i = HEADER;
        while (i < CRC_AT && record[i] == flash_byte(current + i)) ++i;
        if (i == CRC_AT) return true;
    }
    uint16_t next = (!current || current == END - STRIDE) ? BASE : current + STRIDE;
    record[0] = FORMAT;
    record[1] = LENGTH;
    record[2] = generation + 1;
    record[3] = (uint16_t)(generation + 1) >> 8;
    uint16_t crc = checksum();
    record[CRC_AT] = crc;
    record[CRC_AT + 1] = crc >> 8;
    record[COMMIT] = 0xa5;
#ifndef SH68F90_EEPROM_TEST
    sh68f90_eeprom_before_write();
#endif
    if (!save(next)) return false;
    current = next;
    ++generation;
    return true;
}

void sh68f90_eeprom_flush(void) {
#ifdef EEPROM_SHADOW_ENABLE
    if (past) return; // Never publish unconfirmed data.
#endif
    if (!dirty) return;
    dirty = false; // No automatic erase loop if the flash is unavailable.
    publish();
}

#ifdef EEPROM_SHADOW_ENABLE
uint8_t *eeprom_shadow_begin(uint16_t offset, uint16_t length) {
    if (past || !length || offset >= EEPROM_SIZE || length > EEPROM_SIZE - offset) return NULL;
    // Even a clean shadow can differ after an earlier failed deferred save.
    if (!publish()) return NULL;
    dirty = false;
    first = offset;
    past  = offset + length;
    return record + HEADER + offset;
}

bool eeprom_shadow_commit(void) {
    if (!past) return false;
    if (!publish()) {
        eeprom_shadow_abort();
        return false;
    }
    past  = 0;
    dirty = false;
    return true;
}
#endif

void sh68f90_eeprom_task(void) {
    if (dirty && timer_elapsed(changed) >= SAVE_DELAY_MS) sh68f90_eeprom_flush();
}

static void mark_dirty(void) {
    changed = timer_read();
    dirty   = true;
}

void eeprom_driver_erase(void) {
#ifdef EEPROM_SHADOW_ENABLE
    revoke();
#endif
    memset(record + HEADER, 0, EEPROM_SIZE);
    mark_dirty();
}

void eeprom_driver_format(bool erase) {
    if (erase) eeprom_driver_erase();
}

void eeprom_read_block(void *buf, const void *addr, size_t len) {
    uintptr_t offset = (uintptr_t)addr;
    memset(buf, 0, len);
    if (offset >= EEPROM_SIZE) return;
    if (len > EEPROM_SIZE - offset) len = EEPROM_SIZE - offset;
#ifdef EEPROM_SHADOW_ENABLE
    if (offset < past && offset + len > first) {
        uint8_t *out = buf;
        while (len--) {
            *out++ = offset >= first && offset < past ? flash_byte(current + HEADER + offset) : record[HEADER + offset];
            ++offset;
        }
        return;
    }
#endif
    memcpy(buf, record + HEADER + offset, len);
}

void eeprom_write_block(const void *buf, void *addr, size_t len) {
    uintptr_t offset = (uintptr_t)addr;
    if (offset >= EEPROM_SIZE) return;
    if (len > EEPROM_SIZE - offset) len = EEPROM_SIZE - offset;
#ifdef EEPROM_SHADOW_ENABLE
    if (len && offset < past && offset + len > first) revoke();
#endif
    uint8_t *dest = record + HEADER + offset;
    if (memcmp(dest, buf, len) == 0) return;
    memcpy(dest, buf, len);
    mark_dirty();
}

#ifndef SH68F90_EEPROM_TEST
void eeprom_driver_task(void) {
    sh68f90_eeprom_task();
}

#    ifdef BOOTMAGIC_ENABLE
#        include "eeconfig.h"
// Bootmagic enters ISP directly, before the next housekeeping pass.
void bootmagic_reset_eeprom(void) {
    eeconfig_disable();
    sh68f90_eeprom_flush();
}
#    endif
#endif
