// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#include "rgb_matrix.h"
#include "confirmation.h"
#include "timer.h"
#ifdef PQP_ENABLE
#    include "pqp/pqp.h"
#    ifdef SUPERLUMI_INSECURE
#        error PQP requires physical confirmation
#    endif
#endif

#if defined(CONFIRMATION_KEY)
#    define CONFIRM_MODE CONFIRMATION_BY_KEY
#    define FIRST_(a, b) a
#    define SECOND_(a, b) b
#    define FIRST(x) FIRST_(x)
#    define SECOND(x) SECOND_(x)
#    define CONFIRM_ROW FIRST(CONFIRMATION_KEY)
#    define CONFIRM_COL SECOND(CONFIRMATION_KEY)
_Static_assert(CONFIRM_ROW < MATRIX_ROWS && CONFIRM_COL < MATRIX_COLS, "CONFIRMATION_KEY must be a matrix position: row, col");
#    if defined(CONFIRMATION_WITH)
#        undef CONFIRM_MODE
#        define CONFIRM_MODE CONFIRMATION_BY_KEYS
#        define WITH_ROW FIRST(CONFIRMATION_WITH)
#        define WITH_COL SECOND(CONFIRMATION_WITH)
_Static_assert(WITH_ROW < MATRIX_ROWS && WITH_COL < MATRIX_COLS, "CONFIRMATION_WITH must be a matrix position: row, col");
_Static_assert(WITH_ROW != CONFIRM_ROW || WITH_COL != CONFIRM_COL, "CONFIRMATION_WITH must be another key than CONFIRMATION_KEY");
#    endif
#else
#    if defined(SUPERLUMI_INSECURE)
#        define CONFIRM_MODE CONFIRMATION_BY_NONE
#    else
#        define CONFIRM_MODE CONFIRMATION_LOCKED
#    endif
// Without a confirm key nothing waits for one, so the code for it compiles away
#    define CONFIRM_ROW 0
#    define CONFIRM_COL 0
#endif
#if !defined(WITH_ROW)
#    define WITH_ROW CONFIRM_ROW // no companion key: the confirm key alone
#    define WITH_COL CONFIRM_COL
#endif
#define WAITS_FOR_KEYS (CONFIRM_MODE == CONFIRMATION_BY_KEY || CONFIRM_MODE == CONFIRMATION_BY_KEYS)

// Uploaders wait for the blink to count before they ask for the keys, and the user needs time to find them
_Static_assert(CONFIRMATION_TIMEOUT >= 5000, "CONFIRMATION_TIMEOUT must be at least 5000 ms");

// How uploads are confirmed: keys without an LED can't blink, so they count as none
uint8_t confirmation_mode(void) {
    if (WAITS_FOR_KEYS && (g_led_config.matrix_co[CONFIRM_ROW][CONFIRM_COL] == NO_LED || g_led_config.matrix_co[WITH_ROW][WITH_COL] == NO_LED)) {
#if defined(SUPERLUMI_INSECURE)
        return CONFIRMATION_BY_NONE;
#else
        return CONFIRMATION_LOCKED;
#endif
    }
    return CONFIRM_MODE;
}

enum { BLINK_NONE, BLINK_DARK, BLINK_LIT, WATCH_LIT };
#define BLINK_SEEN 500 // ms the blink has to show on the LEDs, both lit and dark, before the confirm key counts

static uint8_t      confirm_status = CONFIRMATION_UNKNOWN; // PENDING while waiting, then how it went
static uint32_t     upload_token;                          // the uploader's, of the upload confirm_status is about
static uint32_t     status_since;                          // when confirm_status last changed
static uint32_t     upload_since;                          // when the last upload started waiting
static bool         disarmed;                              // ended by something other than a key press
static uint32_t     started_at;                            // when the keyboard started
static bool         starting;                              // within CONFIRMATION_COOLDOWN of started_at
static uint32_t     blink_since;                           // when the first frame drew the blink, for its phase
static bool         blink_drawn;                           // a frame drew the blink
static uint8_t      frame_blink;                           // the blink the frame being flushed drew: one of BLINK_*
static uint32_t     seen_since;                            // when the first frame with the blink lit reached the LEDs
static bool         seen_lit, seen_dark;                   // frames with the blink lit, dark, reached the LEDs
static bool         armed;                                 // the required keys were up after the blink was seen
static bool         blink_left;                            // the last frame drew the blink lit, which no frame has drawn over
static bool         has_hidden;
static matrix_row_t hidden[MATRIX_ROWS];                   // taken keys still down: not held for scripts
static matrix_row_t taken_release[MATRIX_ROWS];            // taken presses whose release must not reach the computer either

#ifdef CONFIRMATION_ASYNC_FLUSH
// The renderer can start drawing the next frame before the driver has
// displayed all rows of the previous one. Only the accepted frame counts.
static uint8_t queued_blink;

bool confirmation_queued(void) {
    queued_blink = frame_blink;
    frame_blink  = BLINK_NONE;
    return queued_blink != BLINK_NONE;
}
#endif

static void finish(uint8_t status) {
#ifdef PQP_ENABLE
    if (status == CONFIRMATION_CANCELLED) pqp_abort_upload();
#endif
    confirm_status = status;
    status_since   = timer_read32();
}

bool confirmation_waiting(void) {
    if (!WAITS_FOR_KEYS) return false;
    if (confirm_status == CONFIRMATION_PENDING && timer_elapsed32(status_since) > CONFIRMATION_TIMEOUT) {
        finish(CONFIRMATION_CANCELLED);
    }
    return confirm_status == CONFIRMATION_PENDING;
}

void confirmation_start(uint32_t token) {
    upload_token = token;
    finish(CONFIRMATION_PENDING);
    upload_since = status_since;
    blink_drawn = seen_lit = seen_dark = false;
    frame_blink                        = BLINK_NONE;
#ifdef CONFIRMATION_ASYNC_FLUSH
    queued_blink = BLINK_NONE;
#endif
    armed = disarmed = false;
}

static bool key_is(uint8_t row, uint8_t col, uint8_t key_row, uint8_t key_col) {
    return row == key_row && col == key_col;
}

// No new upload right after one ended, nor before the time of one that something other than a key press ended, nor
// right after the keyboard started: an uploader whose upload the restart ended has to see it's gone first
bool confirmation_cooling_down(void) {
    if (!WAITS_FOR_KEYS) return false;
    if (starting) {
        if (timer_elapsed32(started_at) < CONFIRMATION_COOLDOWN) return true;
        starting = false;
    }
    if (confirm_status == CONFIRMATION_UNKNOWN) return false; // none yet
    return timer_elapsed32(status_since) < CONFIRMATION_COOLDOWN || (disarmed && timer_elapsed32(upload_since) <= CONFIRMATION_TIMEOUT);
}

bool confirmation_key_event(uint8_t row, uint8_t col, bool pressed) {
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
    if (!confirmation_waiting() || !seen_lit) return false;
    has_hidden = true;
    hidden[row] |= bit;
    taken_release[row] |= bit;
    if (!key_is(row, col, CONFIRM_ROW, CONFIRM_COL) && !key_is(row, col, WITH_ROW, WITH_COL)) {
        finish(CONFIRMATION_CANCELLED);
    }
    return true;
}

// The blink has shown on the LEDs, lit and dark, for long enough that the keys can be pressed for it
bool confirmation_ready(void) {
    return seen_lit && seen_dark && timer_elapsed32(seen_since) >= BLINK_SEEN;
}

void confirmation_task(bool can_answer) {
    // No visible indicator on this pass.
    if (!can_answer || !rgb_matrix_is_enabled()) confirmation_lighting_off();
    // Keys let go are no longer held, whether or not their release arrived
    if (has_hidden) {
        has_hidden = false;
        for (uint8_t row = 0; row < MATRIX_ROWS; row++) {
            hidden[row] &= matrix_get_row(row);
            if (hidden[row]) has_hidden = true;
        }
    }

    if (!confirmation_waiting()) return;
    if (!confirmation_ready()) return; // not seen yet
    // Which keys are down: the confirm key and its companion, and any others
    bool all_keys = true, other_keys = false;
    for (uint8_t row = 0; row < MATRIX_ROWS; row++) {
        matrix_row_t keys = (row == CONFIRM_ROW ? (matrix_row_t)1 << CONFIRM_COL : 0) | (row == WITH_ROW ? (matrix_row_t)1 << WITH_COL : 0);
        if ((matrix_get_row(row) & keys) != keys) all_keys = false;
        if (matrix_get_row(row) & ~keys) other_keys = true;
    }
    bool released = !(matrix_get_row(CONFIRM_ROW) & ((matrix_row_t)1 << CONFIRM_COL));
#if defined(PQP_ENABLE) && defined(CONFIRMATION_WITH)
    // A companion held before consent still owes the old map a release.
    // Require a fresh chord before PQP can replace its binding.
    released = released && !(matrix_get_row(WITH_ROW) & ((matrix_row_t)1 << WITH_COL));
#endif
    if (released) {
        armed = true; // a press from now on is a fresh one
    } else if (other_keys) {
        armed = false;              // pressed with another key held: it has to be let go first
    } else if (armed && all_keys) { // in either order: the confirm key alone so far keeps it armed
        // The confirming keys aren't held for the script they start, even one held from before the upload
        has_hidden = true;
        hidden[CONFIRM_ROW] |= (matrix_row_t)1 << CONFIRM_COL;
        hidden[WITH_ROW] |= (matrix_row_t)1 << WITH_COL;
        finish(confirmation_apply());
    }
}

static void cancel_pending(void) {
    if (confirmation_waiting()) {
        finish(CONFIRMATION_CANCELLED);
        disarmed = true;
    }
}

void confirmation_lighting_off(void) {
#ifdef PQP_ENABLE
    pqp_cancel_visible();
#endif
    cancel_pending();
}

void confirmation_cancel_upload(void) {
#ifdef PQP_ENABLE
    // A deferred command or WATCH has physical consent but still needs its host.
    // Keep the result of an already committed upload and its cooldown.
    if (pqp_cancel() && confirm_status == 0) confirm_status = CONFIRMATION_CANCELLED;
#endif
    cancel_pending();
}

// The keys to press together blink: the confirm key, and the one to press with it (the same key if there's none)
static void draw_blink(uint8_t v) {
    rgb_matrix_set_color(g_led_config.matrix_co[CONFIRM_ROW][CONFIRM_COL], v, v, v);
    rgb_matrix_set_color(g_led_config.matrix_co[WITH_ROW][WITH_COL], v, v, v);
}

void confirmation_indicators(void) {
#ifdef PQP_ENABLE
    if (pqp_watching()) {
        frame_blink = WATCH_LIT;
        draw_blink(RGB_MATRIX_MAXIMUM_BRIGHTNESS);
        blink_left = true;
        return;
    }
#endif
    if (!confirmation_waiting()) {
        if (blink_left) draw_blink(0);
        blink_left = false;
        return;
    }
    // With the lighting off (RGB_MATRIX_INDICATORS_WHEN_DISABLED), confirming couldn't start the script anyway
    if (!rgb_matrix_is_enabled()) {
        confirmation_lighting_off();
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

void confirmation_flushed(void) {
#ifdef CONFIRMATION_ASYNC_FLUSH
    uint8_t blink = queued_blink;
    queued_blink  = BLINK_NONE;
#else
    uint8_t blink = frame_blink;
    frame_blink   = BLINK_NONE;
#endif
#ifdef PQP_ENABLE
    if (blink == WATCH_LIT) pqp_watch_flushed();
#endif
    if (blink != BLINK_NONE && confirmation_waiting()) {
        if (blink == BLINK_LIT) {
            // The time counts from the first sight of the blink: a dark frame on keys that were dark shows nothing
            if (!seen_lit) seen_since = timer_read32();
            seen_lit = true;
        } else if (seen_lit) {
            seen_dark = true; // after the keys lit up: a dark frame before that may have changed nothing
        }
    }
}

const matrix_row_t *confirmation_hidden_keys(void) {
    return hidden;
}

void confirmation_init(void) {
    started_at = timer_read32();
    starting   = true;
}

uint8_t confirmation_status(uint32_t token) {
    confirmation_waiting();
    return token == upload_token ? confirm_status : CONFIRMATION_UNKNOWN;
}
