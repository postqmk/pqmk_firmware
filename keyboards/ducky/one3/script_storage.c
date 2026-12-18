// SPDX-License-Identifier: GPL-2.0-or-later
// One 3 SuperLumi storage. Each copy uses a metadata page and a
// separate 2 KiB payload page, so even a maximum-size image fits.
#include QMK_KEYBOARD_H
#ifdef SUPERLUMI_ENABLE
#    include "flash_layout.h"
#    include "rgb.h"
#    include "superlumi.h"
#    include "usb_device_state.h"
#    include <string.h>

#    define FLASH_WORD(addr) (*(const volatile uint32_t *)(addr))
#    define SCRIPT_TAG 0x314c5344u // DSL1

typedef struct {
    uint32_t tag;
    uint32_t serial;
    uint32_t length;
    uint32_t checksum;
} script_header_t;

typedef struct {
    uint32_t meta;
    uint32_t data;
} script_slot_t;

_Static_assert(sizeof(script_header_t) == 16 && SUPERLUMI_MAX_IMAGE <= DUCKY_PAGE, "Script slot overflow");
static script_slot_t slots[2];
static const script_slot_t *active;

static const script_slot_t *other(void) {
    return active == &slots[0] ? &slots[1] : &slots[0];
}

static uint32_t hash_bytes(uint32_t hash, const uint8_t *bytes, uint32_t length) {
    while (length--) hash = (hash ^ *bytes++) * 16777619u;
    return hash;
}

static uint32_t checksum(const script_header_t *header, const uint8_t *data) {
    // The top bit must be clear so erased flash never commits a slot.
    uint32_t hash = hash_bytes(2166136261u, (const uint8_t *)header, offsetof(script_header_t, checksum));
    return hash_bytes(hash, data, header->length) & 0x7fffffffu;
}

static bool valid(const script_slot_t *slot) {
    const script_header_t *header = (const script_header_t *)slot->meta;
    if (header->tag != SCRIPT_TAG || !header->length || header->length > SUPERLUMI_MAX_IMAGE) return false;
    return header->checksum == checksum(header, (const uint8_t *)slot->data);
}

static bool erased(uint32_t start, uint32_t end) {
    for (; start < end; start += 4)
        if (FLASH_WORD(start) != UINT32_MAX) return false;
    return true;
}

// Write the tag first and erase it last. A torn save is recognizable even
// when its checksum never reached flash. Foreign pages are never reclaimed.
static bool usable(const script_slot_t *slot) {
    if (FLASH_WORD(slot->meta) == SCRIPT_TAG) {
        return erased(slot->meta + sizeof(script_header_t), slot->meta + DUCKY_PAGE);
    }
    return erased(slot->meta, slot->meta + DUCKY_PAGE) && erased(slot->data, slot->data + DUCKY_PAGE);
}

static bool clear_slot(const script_slot_t *slot) {
    if (!usable(slot)) return false;
    if (FLASH_WORD(slot->meta) != SCRIPT_TAG) return true;
    if (!erased(slot->data, slot->data + DUCKY_PAGE) && !ducky_script_flash_erase(slot->data)) return false;
    return ducky_script_flash_erase(slot->meta);
}

bool superlumi_storage_available(void) {
    return ducky_script_base() != 0;
}

static const script_slot_t *latest(uint32_t base, script_slot_t pair[2]) {
    pair[0] = (script_slot_t){base + DUCKY_META_A * DUCKY_PAGE, base + DUCKY_DATA_A * DUCKY_PAGE};
    pair[1] = (script_slot_t){base + DUCKY_META_B * DUCKY_PAGE, base + DUCKY_DATA_B * DUCKY_PAGE};
    if (!valid(&pair[0])) return valid(&pair[1]) ? &pair[1] : NULL;
    if (valid(&pair[1]) && (int32_t)(FLASH_WORD(pair[1].meta + 4) - FLASH_WORD(pair[0].meta + 4)) > 0) return &pair[1];
    return &pair[0];
}

static bool replace(const uint8_t *data, uint16_t length);

void superlumi_storage_init(void) {
    uint32_t base = ducky_script_base();
    active = base ? latest(base, slots) : NULL;
#    ifdef ONE3_DATA_FLASH
    if (base && ducky_script_import_pending()) {
        script_slot_t previous[2];
        const script_slot_t *old = latest(DUCKY_OLD_AREA, previous);
        if (old) {
            uint32_t length = FLASH_WORD(old->meta + 8);
            const uint8_t *data = (const uint8_t *)old->data;
            if (!active || FLASH_WORD(active->meta + 8) != length || memcmp(data, (const void *)active->data, length)) {
                if (!replace(data, length)) return;
            }
        }
        // Never resurrect an old APROM script after the user erases it.
        ducky_script_import_done();
    }
#    endif
}

bool superlumi_storage_read(uint16_t offset, uint8_t *data, uint16_t length) {
    if (!ducky_script_base() || (uint32_t)offset + length > SUPERLUMI_MAX_IMAGE) return false;
    if (active) {
        memcpy(data, (const void *)(active->data + offset), length);
    } else {
        memset(data, 0xff, length);
    }
    return true;
}

static bool pause_rgb(void) {
    if (!ducky_script_base() || usb_device_state_get_configure_state() != USB_DEVICE_STATE_CONFIGURED) return false;
#    ifdef ONE3_DATA_FLASH
    // A retry after reset must never undo a later save or erase.
    if (ducky_script_import_pending()) return false;
#    endif
    // The raw HID callback is synchronous. Give an in-flight row time to
    // finish with interrupts enabled, but never block on a wedged channel.
    for (unsigned tries = 0; tries < 48000; ++tries)
        if (ducky_rgb_pause_storage(false)) return true;
    return false;
}

static bool replace(const uint8_t *data, uint16_t length) {
    const script_slot_t *slot = other();
    if (!active && !usable(slot)) slot = &slots[1];
    if (!clear_slot(slot)) return false;

    script_header_t header = {SCRIPT_TAG, active ? FLASH_WORD(active->meta + 4) + 1u : 1u, length, 0};
    if (!ducky_script_flash_word(slot->meta, header.tag) || !ducky_script_flash_word(slot->meta + 4, header.serial) ||
        !ducky_script_flash_word(slot->meta + 8, length)) return false;

    for (unsigned i = 0; i < length; i += 4) {
        uint32_t word = UINT32_MAX;
        memcpy(&word, data + i, length - i < 4 ? length - i : 4);
        if (!ducky_script_flash_word(slot->data + i, word)) return false;
    }
    // Only the last word makes this copy visible. Keep the prior image for recovery.
    if (!ducky_script_flash_word(slot->meta + 12, checksum(&header, data)) || !valid(slot)) return false;
    active = slot;
    return true;
}

bool superlumi_storage_write(const uint8_t *data, uint16_t length) {
    if (!length || length > SUPERLUMI_MAX_IMAGE || !pause_rgb()) return false;
    bool ok = replace(data, length);
    ducky_rgb_resume_storage();
    return ok;
}

bool superlumi_storage_erase(void) {
    if (!pause_rgb()) return false;
    // Remove the older copy first so a reset cannot bring it back.
    const script_slot_t *old = other();
    bool ok = FLASH_WORD(old->meta) != SCRIPT_TAG || clear_slot(old);
    if (ok && active) ok = clear_slot(active);
    superlumi_storage_init();
    ducky_rgb_resume_storage();
    return ok;
}
#endif
