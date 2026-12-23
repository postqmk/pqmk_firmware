// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

// SuperLumi virtual machine: loads, verifies and runs compiled lighting scripts.
//
// The VM only depends on the RGB matrix globals and functions an effect uses (g_led_config, g_rgb_timer,
// rgb_matrix_config, g_last_hit_tracker, rgb_matrix_set_color, ...), so it builds both in the firmware and in the
// host test harness, which supplies its own versions of those.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "matrix.h"
#include "rgb_matrix.h"

#define SL_MAGIC_0 'S'
#define SL_MAGIC_1 'L'
#define SL_VERSION 3

#ifndef SUPERLUMI_MAX_IMAGE
#    define SUPERLUMI_MAX_IMAGE 2048
#endif
#ifndef SUPERLUMI_ARENA_SIZE
#    define SUPERLUMI_ARENA_SIZE 1024
#endif
// Instructions per frame, shared by its init, update and render calls; a frame that runs out ends there
#ifndef SUPERLUMI_MAX_OPS
#    define SUPERLUMI_MAX_OPS 200000
#endif
// Instructions per slice: the most a script runs before the keyboard gets on with everything else
#ifndef SUPERLUMI_SLICE_OPS
#    define SUPERLUMI_SLICE_OPS 2000
#endif

#define SL_MAX_GLOBALS 32
#define SL_MAX_LOCALS 32
#define SL_MAX_ARRAYS 6
#define SL_STACK_SIZE 16
#define SL_NO_HANDLER 0xFFFF

// Fixed header size before the global initial values
#define SL_HEADER_SIZE 14

// The script's sections: update runs once per frame, render once per LED, init when the script starts
typedef enum {
    SL_HANDLER_UPDATE,
    SL_HANDLER_RENDER,
    SL_HANDLER_INIT,
    SL_HANDLER_COUNT,
} sl_handler_t;

// Array elements: bytes (flags, 0..255) or 32-bit words (numbers)
typedef enum {
    SL_TYPE_U8,
    SL_TYPE_I32,
    SL_TYPE_COUNT,
} sl_type_t;

// Array dimensions: 1..250 are constants, these resolve on the keyboard
#define SL_DIM_NONE 0x00
#define SL_DIM_LEDS 0xFD
#define SL_DIM_ROWS 0xFE
#define SL_DIM_COLS 0xFF
#define SL_DIM_MAX_CONST 250

typedef enum {
    SL_OK,
    SL_ERR_SIZE,    // image too small, too large, or lengths don't add up
    SL_ERR_MAGIC,   // not a SuperLumi image, or an unsupported version
    SL_ERR_CRC,     // checksum mismatch
    SL_ERR_LIMITS,  // too many globals, locals or arrays, or arrays don't fit the arena
    SL_ERR_HANDLER, // a handler offset is invalid
    SL_ERR_OPCODE,  // unknown opcode or truncated operand
    SL_ERR_OPERAND, // operand out of range
    SL_ERR_JUMP,    // jump to a non-instruction boundary or out of the code
    SL_ERR_STACK,   // stack underflow, overflow or inconsistent depth
    SL_ERR_FALLOFF, // a code path runs past the end of the code
    SL_ERR_BUDGET,  // runtime: a frame ran out of instructions
} sl_error_t;

// Unused numbers are unknown opcodes
// clang-format off
typedef enum {
    SL_OP_PUSH8 = 0x01, SL_OP_PUSH16, SL_OP_PUSH32,
    SL_OP_LOADG, SL_OP_STOREG, SL_OP_LOADL, SL_OP_STOREL, SL_OP_LOADA, SL_OP_STOREA,
    SL_OP_VAR, SL_OP_CALL,
    SL_OP_TEEL, // stores the top value in a local (u8) and keeps it
    SL_OP_VARM, // a built-in value (u8) times an i32
    SL_OP_ADDL, // adds an i32 to a local (u8)

    SL_OP_ADD = 0x10, SL_OP_SUB, SL_OP_MUL, SL_OP_DIV, SL_OP_MOD, SL_OP_AND,
    SL_OP_SHL = 0x17, SL_OP_SHR, SL_OP_EQ, SL_OP_NE, SL_OP_LT, SL_OP_LE, SL_OP_GT, SL_OP_GE,

    SL_OP_NEG = 0x20, SL_OP_LNOT, SL_OP_BOOL,

    SL_OP_JMP = 0x30, SL_OP_JZ, SL_OP_JNZ,

    SL_OP_RET = 0x38, SL_OP_RETV,

    // Pop two values and jump if the comparison holds
    SL_OP_JEQ = 0x3A, SL_OP_JNE, SL_OP_JLT, SL_OP_JLE, SL_OP_JGT, SL_OP_JGE,

    // The top value with a constant operand: addi, muli, fmuli and andi carry an i32, shli and shri a u8
    SL_OP_ADDI = 0x40, SL_OP_MULI, SL_OP_FMULI, SL_OP_ANDI, SL_OP_SHLI, SL_OP_SHRI,

    SL_OP_LIMIT, // one past the highest opcode
} sl_opcode_t;

// Built-in values (SL_OP_VAR), in the keyboard's own units
typedef enum {
    SL_VAR_SPEED, SL_VAR_HUE, SL_VAR_SAT,
    SL_VAR_LEDS, SL_VAR_ROWS, SL_VAR_COLS, SL_VAR_CX, SL_VAR_CY, SL_VAR_HITS,
    SL_VAR_LED, SL_VAR_X, SL_VAR_Y, SL_VAR_DT, SL_VAR_NEW_HITS,
    SL_VAR_HOST0, SL_VAR_HOST1, SL_VAR_HOST2, SL_VAR_HOST3,
    SL_VAR_COUNT,
} sl_var_t;

// Built-in functions (SL_OP_CALL); every call pushes one value. Numbers are 16.16 fixed point, except LED, matrix
// and hit values, which are whole numbers in the keyboard's units. Colours are 0xRRGGBB, with flags in the top byte:
// SL_COLOR_RAW (from rgb_raw()) skips the brightness curve, for channels meant as they are.
#define SL_COLOR_RAW 0x01000000
typedef enum {
    SL_FN_RAND, SL_FN_ABS, SL_FN_MIN, SL_FN_MAX, SL_FN_CLAMP,
    SL_FN_LED_X, SL_FN_LED_Y, SL_FN_LED_FLAGS, SL_FN_MATRIX_LED, SL_FN_HIT_X, SL_FN_HIT_Y, SL_FN_HIT_INDEX, SL_FN_HIT_TICK,
    SL_FN_KEY_DOWN, SL_FN_MUL, SL_FN_DIV, SL_FN_SIN, SL_FN_COS, SL_FN_SQRT, SL_FN_POW, SL_FN_DIST, SL_FN_LERP,
    SL_FN_ROUND, SL_FN_HSV, SL_FN_RGB, SL_FN_ATAN2, SL_FN_RGB_RAW,
    SL_FN_COUNT,
} sl_fn_t;
// clang-format on

// Verifies an image and, if it's valid, makes it the running script. On error the running script is unchanged.
sl_error_t sl_load(const uint8_t *image, uint16_t length);
// Checks an image as sl_load() does, without loading it
sl_error_t sl_check(const uint8_t *image, uint16_t length);

// Stops running any script.
void sl_unload(void);

// Keys scripts don't see held (one row each, NULL for none): the keys that answered an upload aren't typing (superlumi.c)
void sl_hide_keys(const matrix_row_t *keys);

// Takes the held keys a frame's script will see, and counts the hits since the last time, at the moment the RGB matrix
// takes the recent hits (rgb_task_start()), so all come from the same matrix scan
void sl_take_keys(void);
#ifdef PQP_ENABLE
void sl_host_values(const uint8_t values[4]);
void sl_read_leds(uint8_t start, uint8_t count, uint8_t *out);
#endif

// The RGB matrix recorded a hit (process_rgb_matrix())
void sl_note_hit(void);

bool sl_is_loaded(void);

// The running script's image, for saving it; length 0 if there is none.
const uint8_t *sl_image(uint16_t *length);

// The effect function: starts a frame with QMK's, runs the script for a slice, and draws this call's LEDs.
bool sl_render(effect_params_t *params);

// Runs the script's frame on by one slice; rgb_matrix_task() calls it on its passes between render calls while the
// SCRIPT effect is selected
void sl_task(void);

// The last runtime error (SL_ERR_BUDGET), or SL_OK. Cleared by sl_load().
sl_error_t sl_runtime_error(void);

#ifdef SUPERLUMI_HOST_TEST
// For the host test harness: a global's value, one handler run to its end with the given inputs (its value, 0 for none,
// -1 if it ran out of instructions; init starts the script over as the effect does), and the frame's progress and instruction counts
int32_t  sl_debug_global(uint8_t index);
int32_t  sl_debug_call(uint8_t handler, int32_t led, int32_t x, int32_t y, int32_t dt);
uint32_t sl_debug_peak_ops(void);      // the most instructions a frame used since the last call
uint32_t sl_debug_peak_call_ops(void); // the most instructions one slice ran since the last call
uint32_t sl_debug_checks(void);        // instructions the verifier checked in the last load
uint32_t sl_debug_passes(void);        // passes over the code the verifier needed in the last load
void     sl_debug_finish_frame(void);  // runs the frame to its end and draws every LED
void     sl_debug_slice(uint32_t ops); // instructions per slice
bool     sl_debug_frame_done(void);
#endif
