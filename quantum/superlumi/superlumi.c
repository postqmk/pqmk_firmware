// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#include "superlumi.h"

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

#if defined(SUPERLUMI_CONFIRM_KEY)
#    define CONFIRM_MODE SUPERLUMI_CONFIRM_BY_KEY
#    define FIRST_(a, b) a
#    define SECOND_(a, b) b
#    define FIRST(x) FIRST_(x)
#    define SECOND(x) SECOND_(x)
#    define CONFIRM_ROW FIRST(SUPERLUMI_CONFIRM_KEY)
#    define CONFIRM_COL SECOND(SUPERLUMI_CONFIRM_KEY)
_Static_assert(CONFIRM_ROW < MATRIX_ROWS && CONFIRM_COL < MATRIX_COLS, "SUPERLUMI_CONFIRM_KEY must be a matrix position: row, col");
#    if defined(SUPERLUMI_CONFIRM_WITH)
#        undef CONFIRM_MODE
#        define CONFIRM_MODE SUPERLUMI_CONFIRM_BY_KEYS
#        define WITH_ROW FIRST(SUPERLUMI_CONFIRM_WITH)
#        define WITH_COL SECOND(SUPERLUMI_CONFIRM_WITH)
_Static_assert(WITH_ROW < MATRIX_ROWS && WITH_COL < MATRIX_COLS, "SUPERLUMI_CONFIRM_WITH must be a matrix position: row, col");
_Static_assert(WITH_ROW != CONFIRM_ROW || WITH_COL != CONFIRM_COL, "SUPERLUMI_CONFIRM_WITH must be another key than SUPERLUMI_CONFIRM_KEY");
#    endif
#else
#    if defined(SUPERLUMI_INSECURE)
#        define CONFIRM_MODE SUPERLUMI_CONFIRM_BY_NONE
#    else
#        define CONFIRM_MODE SUPERLUMI_CONFIRM_LOCKED
#    endif
// Without a confirm key nothing waits for one, so the code for it compiles away
#    define CONFIRM_ROW 0
#    define CONFIRM_COL 0
#endif
#if !defined(WITH_ROW)
#    define WITH_ROW CONFIRM_ROW // no companion key: the confirm key alone
#    define WITH_COL CONFIRM_COL
#endif
#define WAITS_FOR_KEYS (CONFIRM_MODE == SUPERLUMI_CONFIRM_BY_KEY || CONFIRM_MODE == SUPERLUMI_CONFIRM_BY_KEYS)

// Uploaders wait for the blink to count before they ask for the keys, and the user needs time to find them
_Static_assert(SUPERLUMI_CONFIRM_TIMEOUT >= 5000, "SUPERLUMI_CONFIRM_TIMEOUT must be at least 5000 ms");

// How uploads are confirmed: keys without an LED can't blink, so they count as none
static uint8_t confirm_mode(void) {
    if (WAITS_FOR_KEYS && (g_led_config.matrix_co[CONFIRM_ROW][CONFIRM_COL] == NO_LED || g_led_config.matrix_co[WITH_ROW][WITH_COL] == NO_LED)) {
#if defined(SUPERLUMI_INSECURE)
        return SUPERLUMI_CONFIRM_BY_NONE;
#else
        return SUPERLUMI_CONFIRM_LOCKED;
#endif
    }
    return CONFIRM_MODE;
}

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

enum { BLINK_NONE, BLINK_DARK, BLINK_LIT };
#define BLINK_SEEN 500 // ms the blink has to show on the LEDs, both lit and dark, before the confirm key counts

static uint8_t      confirm_status = SUPERLUMI_STATUS_NO_SCRIPT; // PENDING while waiting, then how it went
static uint32_t     upload_token;                                // the uploader's, of the upload confirm_status is about
static uint32_t     status_since;                                // when confirm_status last changed
static uint32_t     upload_since;                                // when the last upload started waiting
static bool         disarmed;                                    // ended by something other than a key press
static uint32_t     started_at;                                  // when the keyboard started
static bool         starting;                                    // within SUPERLUMI_CONFIRM_COOLDOWN of started_at
static uint32_t     blink_since;                                 // when the first frame drew the blink, for its phase
static bool         blink_drawn;                                 // a frame drew the blink
static uint8_t      frame_blink;                                 // the blink the frame being flushed drew: one of BLINK_*
static uint32_t     seen_since;                                  // when the first frame with the blink lit reached the LEDs
static bool         seen_lit, seen_dark;                         // frames with the blink lit, dark, reached the LEDs
static bool         armed;                                       // the confirm key was up since the blink was seen
static bool         blink_left;                                  // the last frame drew the blink lit, which no frame has drawn over
static matrix_row_t hidden[MATRIX_ROWS];                         // taken keys still down: not held for scripts
static matrix_row_t taken_release[MATRIX_ROWS];                  // taken presses whose release must not reach the computer either

static void finish(uint8_t status) {
    confirm_status = status;
    status_since   = timer_read32();
}

static bool waiting(void) {
    if (!WAITS_FOR_KEYS) return false;
    if (confirm_status == SUPERLUMI_STATUS_PENDING && timer_elapsed32(status_since) > SUPERLUMI_CONFIRM_TIMEOUT) {
        finish(SUPERLUMI_STATUS_CANCELLED);
    }
    return confirm_status == SUPERLUMI_STATUS_PENDING;
}

static void start_waiting(uint32_t token) {
    upload_token = token;
    finish(SUPERLUMI_STATUS_PENDING);
    upload_since = status_since;
    blink_drawn = seen_lit = seen_dark = false;
    frame_blink                        = BLINK_NONE;
    armed = disarmed = false;
}

static bool key_is(uint8_t row, uint8_t col, uint8_t key_row, uint8_t key_col) {
    return row == key_row && col == key_col;
}

// No new upload right after one ended, nor before the time of one that something other than a key press ended, nor
// right after the keyboard started: an uploader whose upload the restart ended has to see it's gone first
static bool cooling_down(void) {
    if (!WAITS_FOR_KEYS) return false;
    if (starting) {
        if (timer_elapsed32(started_at) < SUPERLUMI_CONFIRM_COOLDOWN) return true;
        starting = false;
    }
    if (confirm_status == SUPERLUMI_STATUS_NO_SCRIPT) return false; // none yet
    return timer_elapsed32(status_since) < SUPERLUMI_CONFIRM_COOLDOWN || (disarmed && timer_elapsed32(upload_since) <= SUPERLUMI_CONFIRM_TIMEOUT);
}

bool superlumi_key_event(uint8_t row, uint8_t col, bool pressed) {
    matrix_row_t bit = (matrix_row_t)1 << col;
    if (!pressed) {
        // Its press was taken. Decided by events alone: QMK may hold a release back (ghost filtering) after the
        // matrix shows the key up, and a release that never comes leaves a bit the key's next press clears
        bool taken = taken_release[row] & bit;
        taken_release[row] &= ~bit;
        return taken;
    }
    hidden[row] &= ~bit; // a new press: whatever was taken of this key before is over
    taken_release[row] &= ~bit;
    // Only once the keys have lit up: before that, nothing tells the user an upload waits, so a press goes to the
    // computer as usual (and a program can't learn when a key went down from a cancel the user couldn't have seen coming)
    if (!waiting() || !seen_lit) return false;
    hidden[row] |= bit;
    taken_release[row] |= bit;
    if (!key_is(row, col, CONFIRM_ROW, CONFIRM_COL) && !key_is(row, col, WITH_ROW, WITH_COL)) {
        finish(SUPERLUMI_STATUS_CANCELLED);
    }
    return true;
}

// The blink has shown on the LEDs, lit and dark, for long enough that the keys can be pressed for it
static bool blink_counts(void) {
    return seen_lit && seen_dark && timer_elapsed32(seen_since) >= BLINK_SEEN;
}

void superlumi_task(bool can_answer) {
    // Timed out, asleep or off, so the blink can't be seen, or the computer that uploaded is gone
    if (!can_answer || !rgb_matrix_is_enabled()) superlumi_cancel_upload();
    // Keys let go are no longer held, whether or not their release arrived
    for (uint8_t row = 0; row < MATRIX_ROWS; row++) {
        hidden[row] &= matrix_get_row(row);
    }

    if (!waiting()) return;
    if (!blink_counts()) return; // not seen yet
    // Which keys are down: the confirm key and its companion, and any others
    bool all_keys = true, other_keys = false;
    for (uint8_t row = 0; row < MATRIX_ROWS; row++) {
        matrix_row_t keys = (row == CONFIRM_ROW ? (matrix_row_t)1 << CONFIRM_COL : 0) | (row == WITH_ROW ? (matrix_row_t)1 << WITH_COL : 0);
        if ((matrix_get_row(row) & keys) != keys) all_keys = false;
        if (matrix_get_row(row) & ~keys) other_keys = true;
    }
    if (!(matrix_get_row(CONFIRM_ROW) & ((matrix_row_t)1 << CONFIRM_COL))) {
        armed = true; // a press from now on is a fresh one
    } else if (other_keys) {
        armed = false;              // pressed with another key held: it has to be let go first
    } else if (armed && all_keys) { // in either order: the confirm key alone so far keeps it armed
        // The confirming keys aren't held for the script they start, even one held from before the upload
        hidden[CONFIRM_ROW] |= (matrix_row_t)1 << CONFIRM_COL;
        hidden[WITH_ROW] |= (matrix_row_t)1 << WITH_COL;
        finish(start_upload());
    }
}

void superlumi_cancel_upload(void) {
    if (waiting()) {
        finish(SUPERLUMI_STATUS_CANCELLED);
        disarmed = true;
    }
}

// The keys to press together blink: the confirm key, and the one to press with it (the same key if there's none)
static void draw_blink(uint8_t v) {
    rgb_matrix_set_color(g_led_config.matrix_co[CONFIRM_ROW][CONFIRM_COL], v, v, v);
    rgb_matrix_set_color(g_led_config.matrix_co[WITH_ROW][WITH_COL], v, v, v);
}

void superlumi_indicators(void) {
    if (!waiting()) {
        if (blink_left) draw_blink(0);
        blink_left = false;
        return;
    }
    // With the lighting off (RGB_MATRIX_INDICATORS_WHEN_DISABLED), confirming couldn't start the script anyway
    if (!rgb_matrix_is_enabled()) {
        superlumi_cancel_upload();
        return;
    }
    uint32_t now = timer_read32();
    if (!blink_drawn) {
        blink_drawn = true;
        blink_since = now;
    }
    bool lit    = !(((now - blink_since) / 100) & 1); // lit first, so it shows straight away
    frame_blink = lit ? BLINK_LIT : BLINK_DARK;       // counts once the frame reaches the LEDs
    draw_blink(lit ? RGB_MATRIX_MAXIMUM_BRIGHTNESS : 0);
    blink_left = lit; // drawn dark, the keys already are
}

void superlumi_flushed(void) {
    // A frame thrown away before its flush (the effect changed, say) never showed, and the next one overwrites its blink
    if (frame_blink != BLINK_NONE && waiting()) {
        if (frame_blink == BLINK_LIT) {
            // The time counts from the first sight of the blink: a dark frame on keys that were dark shows nothing
            if (!seen_lit) seen_since = timer_read32();
            seen_lit = true;
        } else if (seen_lit) {
            seen_dark = true; // after the keys lit up: a dark frame before that may have changed nothing
        }
    }
    frame_blink = BLINK_NONE;
}

const matrix_row_t *superlumi_hidden_keys(void) {
    return hidden;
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
    rgb_matrix_mode(RGB_MATRIX_SCRIPT);
    eeconfig_force_flush_rgb_matrix(); // now, not later: the saved script and its mode go together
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
        rgb_matrix_mode(RGB_MATRIX_DEFAULT_MODE);
        eeconfig_force_flush_rgb_matrix();
    } else if (rgb_matrix_get_mode() == RGB_MATRIX_SCRIPT) {
        rgb_matrix_mode_noeeprom(saved.mode);
    }
    return storage ? SUPERLUMI_STATUS_OK : SUPERLUMI_STATUS_NO_STORAGE;
}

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
    if ((data[1] == SUPERLUMI_CMD_BEGIN || data[1] == SUPERLUMI_CMD_DATA || data[1] == SUPERLUMI_CMD_COMMIT || data[1] == SUPERLUMI_CMD_SAVE || data[1] == SUPERLUMI_CMD_ERASE) && waiting()) {
        *status = SUPERLUMI_STATUS_BUSY;
        return true;
    }
    if (data[1] == SUPERLUMI_CMD_COMMIT && cooling_down()) {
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
            data[16] = confirm_mode();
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
            if (confirm_mode() == SUPERLUMI_CONFIRM_BY_NONE) {
                *status = start_upload();
                break;
            }
            if (confirm_mode() == SUPERLUMI_CONFIRM_LOCKED) {
                *status = SUPERLUMI_STATUS_LOCKED; // no confirm key, or one that can't blink
                break;
            }
            *status = sl_check(upload, upload_length);
            if (*status == SL_OK) {
                start_waiting(token); // a fresh start: nothing carries over from the last upload
                *status = SUPERLUMI_STATUS_PENDING;
            }
            break;
        }
        case SUPERLUMI_CMD_CONFIRM:
            if (length < 11) {
                *status = SUPERLUMI_STATUS_BAD_LENGTH; // no room for the tag and token
                break;
            }
            waiting();
            *status = token == upload_token ? confirm_status : SUPERLUMI_STATUS_NO_SCRIPT;
            data[7] = *status == SUPERLUMI_STATUS_PENDING && blink_counts(); // the keys count from now on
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

void superlumi_init(void) {
    upload_length = 0;
    started_at    = timer_read32();
    starting      = true;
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
