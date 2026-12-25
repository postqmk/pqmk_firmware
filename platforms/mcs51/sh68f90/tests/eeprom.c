// SPDX-License-Identifier: GPL-2.0-or-later
// Host test. Compile this file alone with a C11 compiler.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SH68F90_EEPROM_TEST
#ifndef EEPROM_SIZE
#    define EEPROM_SIZE 128
#endif
#ifdef EEPROM_SHADOW_ENABLE
static unsigned revoked;
void eeprom_shadow_revoked(void) { ++revoked; }
#endif
#define EECONFIG_SIZE 37

static uint16_t now;
static uint16_t timer_read(void) { return now; }
static uint16_t timer_elapsed(uint16_t then) { return now - then; }
static uint8_t flash[65536], blank;
static unsigned operations, limit, erases[16];
static uint8_t flash_byte(uint16_t address) { return flash[address]; }
static void flash_command(uint16_t address, uint8_t command, uint8_t data) {
    assert(address >= 0xce00 && address < 0xee00);
    if (operations++ >= limit) return;
    if (command == 0xe6) {
        assert(!(address % 512));
        ++erases[(address - 0xce00) / 512];
        memset(flash + address, blank, 512);
    } else {
        assert(command == 0x6e && flash[address] == blank);
        flash[address] = data;
    }
}

#include "../eeprom_sh68f90.c"

static void exercise(uint8_t erased) {
    blank = erased;
    memset(flash, 0x73, sizeof(flash)); // simulate old settings
    memset(erases, 0, sizeof(erases));
    limit = ~0u;
    eeprom_driver_init();
    assert(!current);
    uint8_t readback[EEPROM_SIZE], data[EEPROM_SIZE];
    memset(data, 0x62, sizeof(data));
    now = 65500;
    eeprom_write_block(data, 0, sizeof(data));
    now += 499;
    sh68f90_eeprom_task();
    assert(!current);
    ++now;
    sh68f90_eeprom_task();
    assert(current == BASE);
    eeprom_driver_init();
    eeprom_read_block(readback, 0, sizeof(readback));
    assert(!memcmp(data, readback, sizeof(data)));
    operations = 0;
    eeprom_write_block(data, 0, sizeof(data));
    eeprom_write_block(data, (void *)65535, 3);
    eeprom_read_block(readback, (void *)(EEPROM_SIZE - 1), 3);
    assert(readback[0] == 0x62 && !readback[1] && !readback[2]);
    eeprom_driver_erase();
    eeprom_write_block(data, 0, sizeof(data));
    sh68f90_eeprom_flush();
    assert(operations == 0);

    // Every sector should see exactly two erases, including the first save.
    for (unsigned i = 1; i < 2 * (END - BASE) / STRIDE; ++i) {
        data[0] = i;
        eeprom_write_block(data, 0, 1);
        sh68f90_eeprom_flush();
        eeprom_driver_init();
        assert(generation == i + 1);
    }
    for (unsigned i = 0; i < 16; ++i) assert(erases[i] == 2);

    // Cut power after each possible operation, including the erase on wrap.
    uint8_t original[STRIDE];
    memcpy(original, flash + BASE, STRIDE);
    for (limit = 0; limit <= COMMIT + 1 + FORMAT; ++limit) {
        memcpy(flash + BASE, original, STRIDE);
        eeprom_driver_init();
        operations = 0;
        uint8_t next = 99;
#ifdef EEPROM_SHADOW_ENABLE
        uint8_t *slot = eeprom_shadow_begin(0, EEPROM_SIZE);
        assert(slot);
        *slot = next;
        bool saved = eeprom_shadow_commit();
        assert(saved == (operations <= limit));
        assert(record[HEADER] == (saved ? next : data[0]));
#else
        eeprom_write_block(&next, 0, 1);
        sh68f90_eeprom_flush();
#endif
        unsigned attempts = operations;
        sh68f90_eeprom_task();
        assert(operations == attempts);
        eeprom_driver_init();
        eeprom_read_block(readback, 0, sizeof(readback));
        assert(!memcmp(data + 1, readback + 1, sizeof(data) - 1));
        if (attempts <= limit) {
            assert(generation == 2 * (END - BASE) / STRIDE + 1 && readback[0] == next);
            break;
        }
        assert(generation == 2 * (END - BASE) / STRIDE && readback[0] == generation - 1);
    }
    assert(generation == 2 * (END - BASE) / STRIDE + 1);
    printf("PASS erased %02x, 16 sectors, %u interruption points\n", erased, limit);
    flash[BASE + HEADER + 9] ^= 0x40;
    eeprom_driver_init();
    assert(current == END - STRIDE && generation == 2 * (END - BASE) / STRIDE);
    limit = ~0u;
    memset(flash + BASE, blank, END - BASE);
    eeprom_driver_init();
    generation = 65534;
    for (unsigned i = 0; i < 3; ++i) {
        data[0] = 45 + i;
        eeprom_write_block(data, 0, 1);
        sh68f90_eeprom_flush();
        eeprom_driver_init();
        assert(generation == (uint16_t)(65535u + i));
    }
#ifdef EEPROM_SHADOW_ENABLE
    assert(!eeprom_shadow_begin(0, 0) && !eeprom_shadow_begin(EEPROM_SIZE - 1, 2));
    operations = revoked = 0;
    eeprom_read_block(data, 0, sizeof(data));
    uint8_t *slot = eeprom_shadow_begin(2, 4);
    assert(slot && !eeprom_shadow_begin(0, 1));
    memset(slot, 3, 4);
    uint8_t settings = 42;
    eeprom_write_block(&settings, (void *)1, 1);
    sh68f90_eeprom_flush();
    eeprom_read_block(readback, 0, 7);
    assert(!operations && readback[1] == settings && !memcmp(readback + 2, data + 2, 5));
    eeprom_shadow_abort();
    eeprom_shadow_abort();
    assert(!operations && !memcmp(slot, data + 2, 4) && !eeprom_shadow_commit());
    sh68f90_eeprom_flush();
    eeprom_driver_init();
    assert(record[HEADER + 1] == settings);
    operations = 0;
    assert(eeprom_shadow_begin(2, 4) && eeprom_shadow_commit() && !operations);
    slot = eeprom_shadow_begin(2, 4);
    slot[0] = 99;
    eeprom_write_block(&settings, (void *)3, 1);
    assert(revoked == 1 && slot[0] == data[2] && slot[1] == settings);
    limit = 0;
    assert(!eeprom_shadow_begin(0, 1));
    limit = ~0u;
#endif
    eeprom_driver_format(true);
    sh68f90_eeprom_flush();
    eeprom_driver_init();
    eeprom_read_block(readback, 0, sizeof(readback));
    for (unsigned i = 0; i < sizeof(readback); ++i) assert(!readback[i]);
    assert(flash[BASE - 1] == 0x73 && flash[END] == 0x73);
}

int main(void) {
    exercise(0);
    exercise(0xff);
}
