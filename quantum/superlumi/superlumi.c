// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#include "superlumi.h"
#ifdef PQP_ENABLE
#    include "pqp/pqp.h"
#    ifdef SUPERLUMI_INSECURE
#        error PQP requires physical confirmation
#    endif
#endif

#include <string.h>

#include "eeconfig.h"
#include "matrix.h"
#include "rgb_matrix.h"
#include "timer.h"

/*
 * Raw HID protocol. Requests and replies are one packet each: [0xF5, command, status, ...]. Requests leave the
 * status byte empty; replies keep the first two bytes and set it.
 *
 *   INFO    -> status, protocol version, max image (u16), arena size (u16), LED count, rows, cols, loaded,
 *              runtime error, storage available, active, bytecode version, confirm mode (u8 each)
 *   BEGIN   length (u16)                  -> status
 *   DATA    offset (u16), count, bytes    -> status
 *   READ    offset (u16), count           -> status, offset, count, bytes of the upload
 *   COMMIT  tag (u32), token (u32)        -> status (an SL_* error if the script is rejected), tag
 *   CONFIRM tag (u32), token (u32)        -> status of the upload with that token, tag, keys count (with PENDING)
 *   SAVE                                  -> status, length (u16) and CRC (the image's last two bytes) of the script saved
 *   ERASE                                 -> status
 *
 * Multi-byte values are little endian. The uploader picks the token, a random number, for its upload, and a fresh
 * random tag for each request; replies keep the tag, so the uploader can tell its own replies from those to other
 * programs, and have the token's bytes cleared. COMMIT runs the script without changing the saved mode; SAVE stores the
 * running script and makes the SCRIPT effect the saved mode; ERASE stops the running script, deletes the saved one,
 * and leaves the SCRIPT effect for the saved mode (the default mode if SCRIPT was saved). QMK can't change the effect
 * while the lighting is off, so COMMIT, SAVE and ERASE then report SUPERLUMI_STATUS_LIGHTS_OFF and change nothing
 * else. Without storage, ERASE still stops the running script and leaves the SCRIPT effect, then reports
 * SUPERLUMI_STATUS_NO_STORAGE.
 *
 * Scripts see which keys are pressed, so a program could learn what's typed by uploading scripts and reading their
 * runtime error. So uploads need the user's consent: COMMIT checks the script, then reports SUPERLUMI_STATUS_PENDING
 * while the confirm key (SUPERLUMI_CONFIRM_KEY, a matrix position) blinks, together with
 * SUPERLUMI_CONFIRM_WITH (another matrix position, Fn on the R87 Pro) if the keyboard sets one. Pressing the blinking
 * keys together runs the script. Only a fresh press counts, once the blink has been drawn both lit and dark for a moment, and only with no
 * other key held. Any other key pressed, SUPERLUMI_CONFIRM_TIMEOUT, the lighting not drawing the blink (off, timed
 * out, asleep), any change of power state, or the user choosing another connection cancels, and the running script
 * stays (a connection the keyboard picks by itself only takes the uploader's contact away). Key presses while an
 * upload waits, from the first frame with the keys lit on the LEDs, and their releases, are taken before key processing
 * (superlumi_key_event()), so they reach neither the computer nor the lighting, and scripts don't see those keys held
 * (superlumi_hidden_keys()).
 *
 * All of this is decided once per lighting pass (superlumi_task()) from the debounced matrix and what the last frame
 * drew (superlumi_indicators()), never from the order of key events, which can go missing; key events only cancel,
 * and say which presses to keep from the computer. Power and connection changes, and the lighting being switched off
 * (as it happens, not on the next lighting pass), only ever cancel (superlumi_cancel_upload()). A cancel that isn't the user's key press keeps the upload's place until its time would
 * have run out: otherwise a program that can cause one (turning the lighting off and on over VIA, say) could cancel
 * an upload just as the user is asked to confirm it, and have its own blinking in its place moments later.
 *
 * Other programs see the replies too, so an uploader can't keep its upload to itself; it checks what it's asking the
 * user to confirm instead. While an upload waits, BEGIN, DATA, COMMIT, SAVE and ERASE report SUPERLUMI_STATUS_BUSY, so
 * READ shows exactly what the confirm key would start, and only the user or the time ends it. CONFIRM reports how the upload with that token went: PENDING, OK,
 * CANCELLED, or why the script couldn't start (NO_SCRIPT for a token that isn't the last upload's); with PENDING, byte 7 is 1
 * once the blink has shown long enough for the keys to count, so an uploader knows when to ask for them. Programs only
 * see the keyboard's replies, never each other's requests, so no other program learns the token: after the keyboard
 * restarts, say, another program's upload can't pass for the one an uploader asks the user to confirm. After an upload
 * ends, COMMIT reports COOLDOWN for SUPERLUMI_CONFIRM_COOLDOWN (and, after a cancel that wasn't a key press, until the
 * upload's time would have run out), so a program that keeps cancelling eats at most one key every so often. A key
 * still held then can't confirm the next upload: only a fresh press counts. Without a confirm key, or with one that has no LED, COMMIT reports SUPERLUMI_STATUS_LOCKED,
 * unless SUPERLUMI_INSECURE runs uploads straight away. INFO byte 16 says which (SUPERLUMI_CONFIRM_BY_*).
 */

static uint8_t  upload[SUPERLUMI_MAX_IMAGE];
static uint16_t upload_length;

// The upload as the running script, with the SCRIPT effect selected (not saved)
// What the flash holds, so saving or erasing again leaves it alone: no program can wear it out or hold up the keyboard
// by repeating them. Kept here rather than read back for every SAVE, which would hold it up too; SAVE only reads it
// back when it's not known, at most once per script (see save_script()).
static enum {
    STORED_OTHER,   // something else, or not known (a failed write or erase)
    STORED_NOTHING, // nothing a script could load from
    STORED_RUNNING, // the running script
} stored = STORED_OTHER;

static uint8_t start_upload(void) {
    if (!rgb_matrix_is_enabled()) return SUPERLUMI_STATUS_LIGHTS_OFF;
    uint16_t       running_length;
    const uint8_t *running = sl_image(&running_length);
    bool           same    = running_length == upload_length && memcmp(running, upload, upload_length) == 0;
    uint8_t        status  = sl_load(upload, upload_length);
    if (status == SL_OK) {
        if (stored == STORED_RUNNING && !same) stored = STORED_OTHER; // the saved script is the one before
        rgb_matrix_mode_noeeprom(RGB_MATRIX_SCRIPT);
        // Keys typed before the user agreed are none of the script's business
        rgb_matrix_forget_hits();
    }
    return status;
}

// Whether the flash already holds this image (it says its own length, so a longer one after it can't match): 1 if it
// does, 0 if not, -1 if the flash can't be read
static int8_t storage_holds(const uint8_t *image, uint16_t length) {
    uint8_t chunk[64];
    for (uint32_t at = 0; at < length; at += sizeof(chunk)) { // wider than length: it mustn't wrap
        uint16_t count = length - at < sizeof(chunk) ? length - at : sizeof(chunk);
        if (!superlumi_storage_read(at, chunk, count)) return -1;
        if (memcmp(chunk, &image[at], count) != 0) return 0;
    }
    return 1;
}

static uint8_t save_script(void) {
    if (!superlumi_storage_available()) return SUPERLUMI_STATUS_NO_STORAGE;
    if (!rgb_matrix_is_enabled()) return SUPERLUMI_STATUS_LIGHTS_OFF;
    uint16_t       length;
    const uint8_t *running = sl_image(&length);
    if (length == 0) return SUPERLUMI_STATUS_NO_SCRIPT;
    if (stored == STORED_OTHER) {
        int8_t held = storage_holds(running, length);
        // Unreadable, the flash might hold it all the same: writing would erase it for nothing, and lose it if the
        // write failed too
        if (held < 0) return SUPERLUMI_STATUS_STORAGE;
        if (held) stored = STORED_RUNNING;
    }
    if (stored != STORED_RUNNING) {
        stored = STORED_OTHER; // until the write is done
        if (!superlumi_storage_write(running, length)) return SUPERLUMI_STATUS_STORAGE;
        stored = STORED_RUNNING;
    }
#ifdef PQP_ENABLE
    // Select the script at boot without committing unrelated live previews.
    rgb_config_t saved;
    eeconfig_read_rgb_matrix(&saved);
    saved.enable = true;
    saved.mode   = RGB_MATRIX_SCRIPT;
    rgb_matrix_mode_noeeprom(saved.mode);
    eeconfig_update_rgb_matrix(&saved);
#else
    rgb_matrix_mode(RGB_MATRIX_SCRIPT);
    eeconfig_force_flush_rgb_matrix(); // now, not later: the saved script and its mode go together
#endif
    return SUPERLUMI_STATUS_OK;
}

static uint8_t erase_script(void) {
    if (!rgb_matrix_is_enabled()) return SUPERLUMI_STATUS_LIGHTS_OFF;
    // If the flash can't be erased, nothing changes: the saved script would come back at the next boot anyway
    bool storage = superlumi_storage_available();
    if (storage && stored != STORED_NOTHING) {
        stored = STORED_OTHER; // until the erase is done
        if (!superlumi_storage_erase()) return SUPERLUMI_STATUS_STORAGE;
        stored = STORED_NOTHING;
    }
    sl_unload();
    // Back to the saved effect, or the default one if the script effect was saved
    rgb_config_t saved;
    eeconfig_read_rgb_matrix(&saved);
    if (saved.mode == RGB_MATRIX_SCRIPT) {
#ifdef PQP_ENABLE
        saved.mode = RGB_MATRIX_DEFAULT_MODE;
        rgb_matrix_mode_noeeprom(saved.mode);
        eeconfig_update_rgb_matrix(&saved);
#else
        rgb_matrix_mode(RGB_MATRIX_DEFAULT_MODE);
        eeconfig_force_flush_rgb_matrix();
#endif
    } else if (rgb_matrix_get_mode() == RGB_MATRIX_SCRIPT) {
        rgb_matrix_mode_noeeprom(saved.mode);
    }
    return storage ? SUPERLUMI_STATUS_OK : SUPERLUMI_STATUS_NO_STORAGE;
}

#ifdef PQP_ENABLE
uint8_t *superlumi_upload_buffer(void) { return upload; }

uint8_t pqp_run(uint16_t size) {
    upload_length = size;
    return start_upload();
}

uint8_t pqp_store(bool erase) { return erase ? erase_script() : save_script(); }
#else
uint8_t confirmation_apply(void) { return start_upload(); }

bool superlumi_raw_hid_receive(uint8_t *data, uint8_t length) {
    if (length < 3 || data[0] != SUPERLUMI_RAW_HID_ID) return false;

    uint8_t *status = &data[2];
    // The token is the uploader's alone; every program reading the keyboard sees the reply, so it leaves the token out
    uint32_t token = 0;
    if ((data[1] == SUPERLUMI_CMD_COMMIT || data[1] == SUPERLUMI_CMD_CONFIRM) && length > 7) {
        uint8_t part = length - 7 < sizeof(token) ? length - 7 : sizeof(token); // what a short packet has of it
        memcpy(&token, &data[7], part);
        memset(&data[7], 0, part);
    }
    // While an upload waits for confirmation, nothing takes its place or changes what it would replace: only the
    // keyboard or the time ends it
    if ((data[1] == SUPERLUMI_CMD_BEGIN || data[1] == SUPERLUMI_CMD_DATA || data[1] == SUPERLUMI_CMD_COMMIT || data[1] == SUPERLUMI_CMD_SAVE || data[1] == SUPERLUMI_CMD_ERASE) && confirmation_waiting()) {
        *status = SUPERLUMI_STATUS_BUSY;
        return true;
    }
    if (data[1] == SUPERLUMI_CMD_COMMIT && confirmation_cooling_down()) {
        *status = SUPERLUMI_STATUS_COOLDOWN;
        return true;
    }
    switch (data[1]) {
        case SUPERLUMI_CMD_INFO: {
            if (length < 17) {
                *status = SUPERLUMI_STATUS_BAD_LENGTH;
                break;
            }
            *status  = SUPERLUMI_STATUS_OK;
            data[3]  = SUPERLUMI_PROTOCOL_VERSION;
            data[4]  = SUPERLUMI_MAX_IMAGE & 0xFF;
            data[5]  = SUPERLUMI_MAX_IMAGE >> 8;
            data[6]  = SUPERLUMI_ARENA_SIZE & 0xFF;
            data[7]  = SUPERLUMI_ARENA_SIZE >> 8;
            data[8]  = RGB_MATRIX_LED_COUNT;
            data[9]  = MATRIX_ROWS;
            data[10] = MATRIX_COLS;
            data[11] = sl_is_loaded();
            data[12] = sl_runtime_error();
            data[13] = superlumi_storage_available();
            data[14] = rgb_matrix_get_mode() == RGB_MATRIX_SCRIPT;
            data[15] = SL_VERSION;
            data[16] = confirmation_mode();
            break;
        }
        case SUPERLUMI_CMD_BEGIN: {
            uint16_t total = length < 5 ? 0 : data[3] | (data[4] << 8);
            if (total == 0 || total > SUPERLUMI_MAX_IMAGE) {
                *status = SUPERLUMI_STATUS_BAD_LENGTH;
                break;
            }
            // A fresh start: parts never sent stay zero, which no image passes for (stale bytes could be a whole image,
            // such as the saved one loaded at startup)
            memset(upload, 0, sizeof(upload));
            upload_length = total;
            *status       = SUPERLUMI_STATUS_OK;
            break;
        }
        case SUPERLUMI_CMD_DATA:
        case SUPERLUMI_CMD_READ: {
            if (length < 6 || data[5] > length - 6) {
                *status = SUPERLUMI_STATUS_BAD_LENGTH;
                break;
            }
            uint16_t offset = data[3] | (data[4] << 8);
            uint8_t  count  = data[5];
            if ((uint32_t)offset + count > upload_length) {
                *status = SUPERLUMI_STATUS_BAD_OFFSET;
            } else if (data[1] == SUPERLUMI_CMD_DATA) {
                memcpy(&upload[offset], &data[6], count);
                *status = SUPERLUMI_STATUS_OK;
            } else {
                memcpy(&data[6], &upload[offset], count);
                *status = SUPERLUMI_STATUS_OK;
            }
            break;
        }
        case SUPERLUMI_CMD_COMMIT: {
            if (length < 11) {
                *status = SUPERLUMI_STATUS_BAD_LENGTH; // no room for the tag and token
                break;
            }
            if (upload_length == 0) {
                *status = SUPERLUMI_STATUS_NO_SCRIPT;
                break;
            }
            if (!rgb_matrix_is_enabled()) {
                *status = SUPERLUMI_STATUS_LIGHTS_OFF;
                break;
            }
            if (confirmation_mode() == SUPERLUMI_CONFIRM_BY_NONE) {
                *status = start_upload();
                break;
            }
            if (confirmation_mode() == SUPERLUMI_CONFIRM_LOCKED) {
                *status = SUPERLUMI_STATUS_LOCKED; // no confirm key, or one that can't blink
                break;
            }
            *status = sl_check(upload, upload_length);
            if (*status == SL_OK) {
                confirmation_start(token); // a fresh start: nothing carries over from the last upload
                *status = SUPERLUMI_STATUS_PENDING;
            }
            break;
        }
        case SUPERLUMI_CMD_CONFIRM:
            if (length < 11) {
                *status = SUPERLUMI_STATUS_BAD_LENGTH; // no room for the tag and token
                break;
            }
            *status = confirmation_status(token);
            data[7] = *status == SUPERLUMI_STATUS_PENDING && confirmation_ready(); // the keys count from now on
            break;
        case SUPERLUMI_CMD_SAVE:
            *status = save_script();
            if (*status == SUPERLUMI_STATUS_OK && length >= 7) {
                // Which script that was: what runs might have changed since the uploader's own upload ran (a restart)
                uint16_t       saved_length;
                const uint8_t *saved = sl_image(&saved_length);
                data[3]              = saved_length & 0xFF;
                data[4]              = saved_length >> 8;
                data[5]              = saved[saved_length - 2];
                data[6]              = saved[saved_length - 1];
            }
            break;
        case SUPERLUMI_CMD_ERASE:
            *status = erase_script();
            break;
        default:
            *status = SUPERLUMI_STATUS_BAD_COMMAND;
            break;
    }
    return true;
}

#endif

void superlumi_init(void) {
    upload_length = 0;
    confirmation_init();
    sl_hide_keys(superlumi_hidden_keys());
    if (!superlumi_storage_available()) return;
    superlumi_storage_init();
    // The image says its own length (see superlumi_vm.c); sl_load() checks it and everything else
    if (!superlumi_storage_read(0, upload, SUPERLUMI_MAX_IMAGE)) return; // what it holds stays unknown
    if (sl_load(upload, upload[6] | (upload[7] << 8)) == SL_OK) {
        stored = STORED_RUNNING;
    } else {
        stored = STORED_NOTHING; // erased, or a script this firmware doesn't run: nothing to load either way
        for (uint8_t i = 0; i < 8; i++) {
            if (upload[i] != 0xFF) stored = STORED_OTHER; // erasing is still worth it
        }
    }
}

/*
 * Storage
 */

#if defined(SUPERLUMI_STORAGE_SPI_FLASH)
#    include "flash_spi.h"
#    include "wear_leveling_flash_spi_config.h"

// The first sector after the EEPROM's wear-leveling blocks
#    ifndef SUPERLUMI_SPI_FLASH_ADDRESS
#        define SUPERLUMI_SPI_FLASH_ADDRESS (((WEAR_LEVELING_EXTERNAL_FLASH_BLOCK_OFFSET) + (WEAR_LEVELING_EXTERNAL_FLASH_BLOCK_COUNT)) * (EXTERNAL_FLASH_BLOCK_SIZE))
#    endif

_Static_assert(SUPERLUMI_MAX_IMAGE <= EXTERNAL_FLASH_SECTOR_SIZE, "a script must fit one flash sector");
_Static_assert(SUPERLUMI_SPI_FLASH_ADDRESS % EXTERNAL_FLASH_SECTOR_SIZE == 0, "SUPERLUMI_SPI_FLASH_ADDRESS must start a flash sector");
// Clear of the EEPROM's wear-leveling blocks, which it erases whole
#    define SUPERLUMI_WL_START ((WEAR_LEVELING_EXTERNAL_FLASH_BLOCK_OFFSET) * (EXTERNAL_FLASH_BLOCK_SIZE))
#    define SUPERLUMI_WL_END (((WEAR_LEVELING_EXTERNAL_FLASH_BLOCK_OFFSET) + (WEAR_LEVELING_EXTERNAL_FLASH_BLOCK_COUNT)) * (EXTERNAL_FLASH_BLOCK_SIZE))
_Static_assert(SUPERLUMI_SPI_FLASH_ADDRESS >= SUPERLUMI_WL_END || SUPERLUMI_SPI_FLASH_ADDRESS + EXTERNAL_FLASH_SECTOR_SIZE <= SUPERLUMI_WL_START, "SuperLumi storage must not overlap the EEPROM's wear-leveling blocks");
// Strictly before the last sector: QMK's flash_erase_sector() refuses to erase the last one
_Static_assert(SUPERLUMI_SPI_FLASH_ADDRESS + EXTERNAL_FLASH_SECTOR_SIZE < EXTERNAL_FLASH_SIZE, "SuperLumi storage must end before the flash's last sector");

void superlumi_storage_init(void) {
    // Also done by the wear-leveling EEPROM when it's in the same flash; doing it twice is harmless
    flash_init();
}

bool superlumi_storage_available(void) {
    return true;
}

bool superlumi_storage_read(uint16_t offset, uint8_t *data, uint16_t length) {
    return flash_read_range(SUPERLUMI_SPI_FLASH_ADDRESS + offset, data, length) == FLASH_STATUS_SUCCESS;
}

bool superlumi_storage_erase(void) {
    return flash_erase_sector(SUPERLUMI_SPI_FLASH_ADDRESS) == FLASH_STATUS_SUCCESS;
}

bool superlumi_storage_write(const uint8_t *data, uint16_t length) {
    return superlumi_storage_erase() && flash_write_range(SUPERLUMI_SPI_FLASH_ADDRESS, data, length) == FLASH_STATUS_SUCCESS;
}

#else

__attribute__((weak)) void superlumi_storage_init(void) {}

__attribute__((weak)) bool superlumi_storage_available(void) {
    return false;
}

__attribute__((weak)) bool superlumi_storage_read(uint16_t offset, uint8_t *data, uint16_t length) {
    return false;
}

__attribute__((weak)) bool superlumi_storage_write(const uint8_t *data, uint16_t length) {
    return false;
}

__attribute__((weak)) bool superlumi_storage_erase(void) {
    return false;
}

#endif
