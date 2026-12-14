// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

// SuperLumi: uploadable lighting scripts, run by the SCRIPT RGB matrix effect. See docs/features/superlumi.md.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "superlumi_vm.h"

// First byte of SuperLumi raw HID packets; VIA doesn't use it
#define SUPERLUMI_RAW_HID_ID 0xF5
#define SUPERLUMI_PROTOCOL_VERSION 7

typedef enum {
    SUPERLUMI_CMD_INFO    = 0x00,
    SUPERLUMI_CMD_BEGIN   = 0x01,
    SUPERLUMI_CMD_DATA    = 0x02,
    SUPERLUMI_CMD_COMMIT  = 0x03,
    SUPERLUMI_CMD_SAVE    = 0x04,
    SUPERLUMI_CMD_ERASE   = 0x05,
    SUPERLUMI_CMD_CONFIRM = 0x06,
    SUPERLUMI_CMD_READ    = 0x07,
} superlumi_command_t;

// Status byte in replies; script errors are SL_* values (superlumi_vm.h), these are above them
typedef enum {
    SUPERLUMI_STATUS_OK          = 0,
    SUPERLUMI_STATUS_BAD_COMMAND = 0x80,
    SUPERLUMI_STATUS_BAD_LENGTH  = 0x81,
    SUPERLUMI_STATUS_BAD_OFFSET  = 0x82,
    SUPERLUMI_STATUS_NO_SCRIPT   = 0x83,
    SUPERLUMI_STATUS_NO_STORAGE  = 0x84,
    SUPERLUMI_STATUS_STORAGE     = 0x85,
    SUPERLUMI_STATUS_LIGHTS_OFF  = 0x86,
    SUPERLUMI_STATUS_PENDING     = 0x87, // waiting for the confirm key
    SUPERLUMI_STATUS_CANCELLED   = 0x88, // another key, the time running out, the lighting, power or connection
    SUPERLUMI_STATUS_LOCKED      = 0x89, // the keyboard has no confirm key with an LED, so it takes no uploads
    SUPERLUMI_STATUS_BUSY        = 0x8A, // another upload waits for confirmation
    SUPERLUMI_STATUS_COOLDOWN    = 0x8B, // an upload just ended; try again shortly
} superlumi_status_t;

// How the keyboard confirms uploads (INFO byte 16)
#define SUPERLUMI_CONFIRM_BY_NONE 0 // SUPERLUMI_INSECURE: uploads run straight away
#define SUPERLUMI_CONFIRM_BY_KEY 1  // SUPERLUMI_CONFIRM_KEY: pressing the blinking key confirms them
#define SUPERLUMI_CONFIRM_LOCKED 2  // no confirm key, or one without an LED: uploads are refused
#define SUPERLUMI_CONFIRM_BY_KEYS 3 // SUPERLUMI_CONFIRM_KEY and SUPERLUMI_CONFIRM_WITH: pressing both blinking keys

#ifndef SUPERLUMI_CONFIRM_TIMEOUT
#    define SUPERLUMI_CONFIRM_TIMEOUT 30000 // ms to wait for the confirm key
#endif
#ifndef SUPERLUMI_CONFIRM_COOLDOWN
#    define SUPERLUMI_CONFIRM_COOLDOWN 2000 // ms after an upload ends before the next one can start
#endif

// Loads the saved script, if there is one. Called from rgb_matrix_init().
void superlumi_init(void);

// Handles a raw HID packet if it's a SuperLumi one: replies in place and returns true; the caller sends it.
// VIA calls this. Keymaps with their own raw_hid_receive() can call it too.
bool superlumi_raw_hid_receive(uint8_t *data, uint8_t length);

// While an upload waits for confirmation: answers it with a key event, and returns true if SuperLumi takes the event,
// which then goes neither to key processing nor to the lighting. Called from matrix_task() for every matrix change.
bool superlumi_key_event(uint8_t row, uint8_t col, bool pressed);

// Decides a waiting upload from the matrix: confirms it, cancels it if it can't be answered on this pass
// (can_answer false: the lighting draws no indicators, or the computer that uploaded is gone), and forgets taken keys
// once they're up. Called from rgb_matrix_task() on every pass.
void superlumi_task(bool can_answer);

// Cancels an upload waiting for confirmation. Called on every change that could mean nobody is there to confirm it, or
// that it's no longer theirs to confirm: the lighting not drawing indicators, sleep, USB suspend or reset, a change of
// host, profile or power level.
void superlumi_cancel_upload(void);

// Blinks the confirm key while an upload waits for it. Called after every other indicator, once per frame.
void superlumi_indicators(void);

// The frame superlumi_indicators() drew reached the LEDs: its blink counts towards being seen. Called after every flush.
void superlumi_flushed(void);

// The keys SuperLumi took and that are still held, which scripts don't see held (NULL if none can be).
const matrix_row_t *superlumi_hidden_keys(void);

// Storage for the saved script; the spi_flash backend implements these (SUPERLUMI_STORAGE = spi_flash).
// Without a backend, saving reports SUPERLUMI_STATUS_NO_STORAGE.
void superlumi_storage_init(void);
bool superlumi_storage_available(void);
bool superlumi_storage_read(uint16_t offset, uint8_t *data, uint16_t length);
bool superlumi_storage_write(const uint8_t *data, uint16_t length);
bool superlumi_storage_erase(void);
