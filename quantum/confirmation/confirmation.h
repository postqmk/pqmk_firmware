// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once
#include "matrix.h"
#include <stdbool.h>
#include <stdint.h>

// Reserve the original raw HID result values so legacy script errors and
// PQP operation results can pass through the same confirmation engine.
enum {
    CONFIRMATION_UNKNOWN   = 0x83,
    CONFIRMATION_PENDING   = 0x87,
    CONFIRMATION_CANCELLED = 0x88,
};

#if defined(SUPERLUMI_CONFIRM_KEY) && !defined(CONFIRMATION_KEY)
#    define CONFIRMATION_KEY SUPERLUMI_CONFIRM_KEY
#endif
#if defined(SUPERLUMI_CONFIRM_WITH) && !defined(CONFIRMATION_WITH)
#    define CONFIRMATION_WITH SUPERLUMI_CONFIRM_WITH
#endif
#if defined(SUPERLUMI_CONFIRM_TIMEOUT) && !defined(CONFIRMATION_TIMEOUT)
#    define CONFIRMATION_TIMEOUT SUPERLUMI_CONFIRM_TIMEOUT
#endif
#if defined(SUPERLUMI_CONFIRM_COOLDOWN) && !defined(CONFIRMATION_COOLDOWN)
#    define CONFIRMATION_COOLDOWN SUPERLUMI_CONFIRM_COOLDOWN
#endif
// How the keyboard confirms uploads (INFO byte 16)
#define CONFIRMATION_BY_NONE 0 // SUPERLUMI_INSECURE: uploads run straight away
#define CONFIRMATION_BY_KEY 1  // CONFIRMATION_KEY: pressing the blinking key confirms them
#define CONFIRMATION_LOCKED 2  // no confirm key, or one without an LED: uploads are refused
#define CONFIRMATION_BY_KEYS 3 // CONFIRMATION_KEY and CONFIRMATION_WITH: pressing both blinking keys

#ifndef CONFIRMATION_TIMEOUT
#    define CONFIRMATION_TIMEOUT 30000 // ms to wait for the confirm key
#endif
#ifndef CONFIRMATION_COOLDOWN
#    define CONFIRMATION_COOLDOWN 2000 // ms after an upload ends before the next one can start
#endif

// While an upload waits for confirmation: answers it with a key event, and returns true if confirmation takes the event,
// which then goes neither to key processing nor to the lighting. Called from matrix_task() for every matrix change.
bool confirmation_key_event(uint8_t row, uint8_t col, bool pressed);

// Decides a waiting upload from the matrix: confirms it, cancels it if it can't be answered on this pass
// (can_answer false when the lighting draws no indicators), and forgets taken keys
// once they're up. Called from rgb_matrix_task() on every pass.
void confirmation_task(bool can_answer);

// Loss of the indicator cancels uploads and observation. Ordinary event subscriptions survive.
void confirmation_lighting_off(void);

// Sleep, USB suspend or reset, and host, profile or power changes also end the session.
void confirmation_cancel_upload(void);

// Blinks the confirm key while an upload waits for it. Called after every other indicator, once per frame.
void confirmation_indicators(void);

#ifdef CONFIRMATION_ASYNC_FLUSH
// Snapshot the accepted frame. A true result needs a foreground
// confirmation_flushed() when displayed, before queuing the next frame.
bool confirmation_queued(void);
#endif

// The frame confirmation_indicators() drew reached the LEDs: its blink counts towards being seen. Called after every flush.
void confirmation_flushed(void);

// Held keys consumed by confirmation. Exclude these from scripts and watch reports.
const matrix_row_t *confirmation_hidden_keys(void);

void    confirmation_init(void);
bool    confirmation_waiting(void);
bool    confirmation_ready(void);
bool    confirmation_cooling_down(void);
uint8_t confirmation_mode(void);
void    confirmation_start(uint32_t token);
uint8_t confirmation_status(uint32_t token);
uint8_t confirmation_apply(void);
