// SPDX-License-Identifier: GPL-2.0-or-later
// A transaction borrows one contiguous span from the destination. Until
// confirmation, only the staged blob can read it. No payload lives in PQP.
#ifdef PQP_EEPROM_SHADOW
#    include "eeprom_driver.h"
static uint8_t *staged;

void eeprom_shadow_revoked(void) {
    confirmation_cancel_upload();
}
#else
#    define staged superlumi_upload_buffer()
#endif

void pqp_abort_upload(void) {
#ifdef LOW_POWER_ENABLE
    verifying = false;
#endif
#ifdef PQP_EEPROM_SHADOW
    if (total && target >= BLOB(2, 0) && target <= BLOB(2, 2)) eeprom_shadow_abort();
#endif
    total = 0;
}

static uint16_t checksum(const uint8_t *p, uint16_t n) {
    uint16_t crc = 0xffff;
    while (n--) {
        crc ^= (uint16_t)*p++ << 8;
        for (uint8_t b = 0; b < 8; b++)
            crc = (crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0);
    }
    return crc;
}
static bool writable(uint16_t id) {
#ifdef PQP_DYNAMIC
    if (id == BLOB(8, 0)) return true;
#endif
#ifdef SUPERLUMI_ENABLE
    if (id == BLOB(4, 0)) return true;
#endif
    return id >= BLOB(2, 0) && id <= BLOB(2, 2) && blob_size(id) <= PQP_UPLOAD_CAPACITY;
}

#ifndef PQP_EEPROM_SHADOW
static uint8_t map_write_failed(uint16_t count) {
#    ifdef EEPROM_WEAR_LEVELING
    // Key processing reads the cache immediately. Keep the marker invalid
    // even if publishing it failed, and undo the prefix without more I/O.
    wear_leveling_restore_cache_byte((uintptr_t)NVM, 0);
    for (uint16_t i = 0; i < count; ++i)
        wear_leveling_restore_cache_byte((uintptr_t)address(target, i), staged[i]);
#    endif
    return PQP_NO_STORAGE;
}
#endif

static uint8_t commit_map(void) {
#ifdef PQP_EEPROM_SHADOW
    if (target != BLOB(2, 1)) {
        // [lo, hi, ..., layout] -> [layout, hi, lo, ...]. High bytes
        // are already in place. The macro suffix never moves.
        uint8_t layout = staged[LAYOUT_OFFSET];
        for (uint16_t i = LAYOUT_OFFSET; i; i -= 2) staged[i] = staged[i - 2];
        staged[0] = layout;
    }
    if (!eeprom_shadow_commit()) return PQP_NO_STORAGE;
#else
    if (!invalidate_map()) return PQP_NO_STORAGE;
    for (uint16_t i = 0; i < total; i++) {
        uint8_t *addr = address(target, i);
        uint8_t  next = staged[i];
        // Reuse consumed upload bytes as an undo log, including the byte
        // whose flash write fails. The cache changes before that write.
        staged[i] = eeprom_read_byte(addr);
        if (next == staged[i]) continue;
        eeprom_write_byte(addr, next);
        if (storage_failed() || eeprom_read_byte(addr) != next) return map_write_failed(i + 1);
    }
    eeprom_update_block(signature, NVM, 3);
    uint8_t marker[3];
    eeprom_read_block(marker, NVM, 3);
    if (storage_failed() || memcmp(marker, signature, 3)) return map_write_failed(total);
#endif
    pqp_layout(eeprom_read_byte(NVM + 3));
    return PQP_OK;
}

static uint8_t upload_commit(void) {
    uint8_t result = PQP_OK;
    if (target >= BLOB(2, 0) && target <= BLOB(2, 2)) result = commit_map();
#ifdef SUPERLUMI_ENABLE
    else if (target == BLOB(4, 0)) {
        if (pqp_run(total)) result = PQP_FAILED;
    }
#endif
#ifdef PQP_DYNAMIC
    else if (target == BLOB(8, 0))
        result = install_rules(staged);
#endif
#ifdef LOW_POWER_ENABLE
    verifying  = result == PQP_OK;
    last_write = timer_read32();
#endif
    total = 0;
    return result;
}

static uint8_t upload_begin(uint16_t id, uint16_t length) {
    if (!length || length > PQP_UPLOAD_CAPACITY) return PQP_BAD_REQUEST;
#ifdef SUPERLUMI_ENABLE
    if (id == BLOB(4, 0) && length > SUPERLUMI_MAX_IMAGE) return PQP_BAD_REQUEST;
#endif
    if (!writable(id)) return PQP_UNSUPPORTED;
    if (id != BLOB(4, 0) && length != blob_size(id)) return PQP_BAD_REQUEST;
    if (total || confirmation_waiting() || pqp_watching() || handoff) return PQP_BUSY;
    if (!rgb_matrix_is_enabled()) return PQP_LOCKED;
    // Refuse before borrowing storage if COMMIT cannot yet ask for consent.
    if (confirmation_cooling_down()) return PQP_BUSY;
#ifdef PQP_EEPROM_SHADOW
    if (id >= BLOB(2, 0) && id <= BLOB(2, 2)) {
        uint16_t start = id == BLOB(2, 1) ? DYNAMIC_KEYMAP_MACRO_EEPROM_ADDR : EECONFIG_SIZE + 3;
        staged = eeprom_shadow_begin(start, length);
        if (!staged) return PQP_NO_STORAGE;
    }
#    ifdef SUPERLUMI_ENABLE
    else {
        staged = superlumi_upload_buffer();
    }
#    endif
#endif
    owner  = host_get_active_driver();
    target = id;
    total  = length;
    memset(staged, 0, total);
    written    = 0;
    last_write = timer_read32();
    return PQP_OK;
}

static uint8_t upload_write(const uint8_t *p, uint8_t n) {
    if (confirmation_waiting()) return PQP_BUSY;
    if (n <= 2) return PQP_BAD_REQUEST;
    uint16_t at = get16(p);
    if (at > written || (uint32_t)at + n - 2 > total) return PQP_BAD_REQUEST;
    if (at < written && (at + n - 2 > written || memcmp(staged + at, p + 2, n - 2))) return PQP_BAD_REQUEST;
    if (at == written) {
        memcpy(staged + at, p + 2, n - 2);
        written += n - 2;
    }
    last_write = timer_read32();
    return PQP_OK;
}
