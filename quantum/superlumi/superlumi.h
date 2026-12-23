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

#include "confirmation/confirmation.h"
#ifndef SUPERLUMI_CONFIRM_TIMEOUT
#    define SUPERLUMI_CONFIRM_TIMEOUT CONFIRMATION_TIMEOUT
#endif
#ifndef SUPERLUMI_CONFIRM_COOLDOWN
#    define SUPERLUMI_CONFIRM_COOLDOWN CONFIRMATION_COOLDOWN
#endif
#define SUPERLUMI_CONFIRM_BY_NONE CONFIRMATION_BY_NONE
#define SUPERLUMI_CONFIRM_BY_KEY CONFIRMATION_BY_KEY
#define SUPERLUMI_CONFIRM_LOCKED CONFIRMATION_LOCKED
#define SUPERLUMI_CONFIRM_BY_KEYS CONFIRMATION_BY_KEYS

// Loads the saved script, if there is one. Called from rgb_matrix_init().
void superlumi_init(void);

// Handles a raw HID packet if it's a SuperLumi one: replies in place and returns true; the caller sends it.
// VIA calls this. Keymaps with their own raw_hid_receive() can call it too.
bool superlumi_raw_hid_receive(uint8_t *data, uint8_t length);

#define superlumi_task confirmation_task
#define superlumi_indicators confirmation_indicators
#define superlumi_key_event confirmation_key_event
#define superlumi_cancel_upload confirmation_cancel_upload
#define superlumi_hidden_keys confirmation_hidden_keys
#define superlumi_flushed confirmation_flushed

// Storage for the saved script; the spi_flash backend implements these (SUPERLUMI_STORAGE = spi_flash).
// Without a backend, saving reports SUPERLUMI_STATUS_NO_STORAGE.
void superlumi_storage_init(void);
bool superlumi_storage_available(void);
bool superlumi_storage_read(uint16_t offset, uint8_t *data, uint16_t length);
bool superlumi_storage_write(const uint8_t *data, uint16_t length);
bool superlumi_storage_erase(void);
