// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#include "superlumi_vm.h"

#include <string.h>

// Only run() aligns its labels (see there). GCC applies one function's align-labels to the rest of the file too, unless
// the file sets its own
#pragma GCC optimize("align-labels=1")

#include <lib/lib8tion/lib8tion.h>
#include "led_tables.h"
#include "matrix.h"

// Defined in rgb_matrix.c for its effects; no header declares it
extern const led_point_t k_rgb_matrix_center;

// Lengths, offsets and the INFO reply are 16 bits
_Static_assert(SUPERLUMI_MAX_IMAGE <= 0xFFFF && SUPERLUMI_ARENA_SIZE <= 0xFFFF, "SuperLumi sizes are at most 65535 bytes");

/*
 * Image layout (little endian):
 *
 *   0  'S' 'L'
 *   2  u8  version
 *   3  u8  number of globals
 *   4  u8  number of locals
 *   5  u8  number of arrays
 *   6  u16 image length, including the trailing CRC
 *   8  u16 handler offsets into the code, SL_HANDLER_COUNT of them (SL_NO_HANDLER for none): update, render, init
 *  14  i32 global initial values
 *      3 bytes per array: element type, first dimension, second dimension (SL_DIM_NONE for 1-D)
 *      the code, up to the CRC
 *      u16 CRC-16/CCITT over everything before it
 */

typedef struct {
    uint8_t  type;
    uint8_t  dims;
    uint16_t d1, d2;
    uint16_t offset;
} sl_array_t;

static uint8_t        image[SUPERLUMI_MAX_IMAGE];
static uint16_t       image_len; // 0 while no script runs
static const uint8_t *code;
static uint8_t        nglobals, nlocals;
static uint16_t       handlers[SL_HANDLER_COUNT];
static int32_t        globals[SL_MAX_GLOBALS];
static sl_array_t     arrays[SL_MAX_ARRAYS];
// Array storage: word arrays first, each element 4-aligned, then byte arrays (bytes through arena_bytes)
_Static_assert(SUPERLUMI_ARENA_SIZE % 4 == 0, "SUPERLUMI_ARENA_SIZE must be a multiple of 4");
static int32_t arena[SUPERLUMI_ARENA_SIZE / 4];
#define arena_bytes ((uint8_t *)arena)
static uint32_t last_frame_timer;
// Instructions left for the handler call being run, and what a costly built-in at its end cost beyond them
static uint32_t budget;
static uint32_t overrun;

// A script's frame runs init (when starting over), update, then render for each LED, in slices of at most
// slice_ops instructions: every render call and every pass of rgb_matrix_task() in between runs one, so a slow
// script never holds up the keyboard for long. The frame's results go to colors, which the render calls draw.
typedef enum { STEP_IDLE, STEP_INIT, STEP_UPDATE, STEP_RENDER } sl_step_t;
static sl_step_t step;         // what the frame runs next
static uint8_t   step_led;     // the LED it renders
static bool      pending_init; // a script was loaded: it starts over with the next frame
static bool      need_init;    // the next frame starts with init
static uint32_t  frame_ops;    // the instructions this frame used
_Static_assert(SUPERLUMI_SLICE_OPS > 0, "a slice has to run something");
#ifdef SUPERLUMI_HOST_TEST
static uint32_t slice_ops = SUPERLUMI_SLICE_OPS; // the tests try others
#else
#    define slice_ops SUPERLUMI_SLICE_OPS
#endif
// Each LED's colour from its latest render, before the brightness setting, and whether it's a raw one
static uint8_t colors[RGB_MATRIX_LED_COUNT][3];
static uint8_t raw_colors[(RGB_MATRIX_LED_COUNT + 7) / 8];
// The key hits and held keys as they were when the frame started, so a frame spread over several slices sees them alike
static last_hit_t          hits;
static matrix_row_t        keys_held[MATRIX_ROWS];
static matrix_row_t        keys_taken[MATRIX_ROWS]; // as sl_take_keys() found them, with the hits
static uint8_t             hits_noted;              // hits since the last sl_take_keys()
static uint8_t             hits_taken;              // hits up to the last sl_take_keys(), since the script's last frame
static uint8_t             hits_last;               // of those, the ones the last sl_take_keys() added
static const matrix_row_t *hidden_keys;             // sl_hide_keys()
// A handler call whose slice ran out, paused to resume in the next one
static bool           paused;
static const uint8_t *paused_ip;
static uint8_t        paused_depth;
static int32_t        paused_stack[SL_STACK_SIZE];
static int32_t        paused_locals[SL_MAX_LOCALS];
#define RESUME 0xFFFE
// The matrix position of each LED's key, NO_KEY for LEDs without one
static uint8_t led_row[RGB_MATRIX_LED_COUNT], led_col[RGB_MATRIX_LED_COUNT];
#ifdef SUPERLUMI_HOST_TEST
static uint32_t peak_ops;      // the most instructions a frame used
static uint32_t peak_call_ops; // the most instructions one slice ran
#endif
static sl_error_t runtime_error;
// The built-in values (SL_VAR_*): the settings, hits and dt as the frame started, and the LED render runs for
static int32_t vars[SL_VAR_COUNT];

#define NO_KEY 0xFF

// clang-format off
// In RAM: read on every call that call() handles, and every flash read waits
static uint8_t fn_arity[SL_FN_COUNT] __attribute__((section(".data.sl_fn_arity"))) = {
    [SL_FN_RAND] = 0, [SL_FN_ABS] = 1, [SL_FN_MIN] = 2, [SL_FN_MAX] = 2, [SL_FN_CLAMP] = 3,
    [SL_FN_LED_X] = 1, [SL_FN_LED_Y] = 1, [SL_FN_LED_FLAGS] = 1, [SL_FN_MATRIX_LED] = 2,
    [SL_FN_HIT_X] = 1, [SL_FN_HIT_Y] = 1, [SL_FN_HIT_INDEX] = 1, [SL_FN_HIT_TICK] = 1, [SL_FN_KEY_DOWN] = 1,
    [SL_FN_MUL] = 2, [SL_FN_DIV] = 2, [SL_FN_SIN] = 1, [SL_FN_COS] = 1, [SL_FN_SQRT] = 1, [SL_FN_POW] = 2,
    [SL_FN_DIST] = 4, [SL_FN_LERP] = 3, [SL_FN_ROUND] = 1, [SL_FN_HSV] = 3, [SL_FN_RGB] = 3, [SL_FN_ATAN2] = 2,
    [SL_FN_RGB_RAW] = 3,
};

// Size of each opcode's operand; -1 for unknown opcodes
#define OPERAND(op, size) [op] = (size) + 1
static const int8_t operand_plus_one[SL_OP_LIMIT] = {
    OPERAND(SL_OP_PUSH8, 1), OPERAND(SL_OP_PUSH16, 2), OPERAND(SL_OP_PUSH32, 4),
    OPERAND(SL_OP_LOADG, 1), OPERAND(SL_OP_STOREG, 1), OPERAND(SL_OP_LOADL, 1), OPERAND(SL_OP_STOREL, 1),
    OPERAND(SL_OP_LOADA, 1), OPERAND(SL_OP_STOREA, 1), OPERAND(SL_OP_VAR, 1), OPERAND(SL_OP_CALL, 1),
    OPERAND(SL_OP_TEEL, 1), OPERAND(SL_OP_VARM, 5), OPERAND(SL_OP_ADDL, 5),
    OPERAND(SL_OP_ADD, 0), OPERAND(SL_OP_SUB, 0), OPERAND(SL_OP_MUL, 0), OPERAND(SL_OP_DIV, 0), OPERAND(SL_OP_MOD, 0),
    OPERAND(SL_OP_AND, 0), OPERAND(SL_OP_SHL, 0), OPERAND(SL_OP_SHR, 0), OPERAND(SL_OP_EQ, 0),
    OPERAND(SL_OP_NE, 0), OPERAND(SL_OP_LT, 0), OPERAND(SL_OP_LE, 0), OPERAND(SL_OP_GT, 0), OPERAND(SL_OP_GE, 0),
    OPERAND(SL_OP_NEG, 0), OPERAND(SL_OP_LNOT, 0), OPERAND(SL_OP_BOOL, 0),
    OPERAND(SL_OP_JMP, 2), OPERAND(SL_OP_JZ, 2), OPERAND(SL_OP_JNZ, 2),
    OPERAND(SL_OP_RET, 0), OPERAND(SL_OP_RETV, 0),
    OPERAND(SL_OP_JEQ, 2), OPERAND(SL_OP_JNE, 2), OPERAND(SL_OP_JLT, 2), OPERAND(SL_OP_JLE, 2), OPERAND(SL_OP_JGT, 2),
    OPERAND(SL_OP_JGE, 2),
    OPERAND(SL_OP_ADDI, 4), OPERAND(SL_OP_MULI, 4), OPERAND(SL_OP_FMULI, 4), OPERAND(SL_OP_ANDI, 4), OPERAND(SL_OP_SHLI, 1),
    OPERAND(SL_OP_SHRI, 1),
};
#undef OPERAND
// clang-format on

static const uint8_t type_size[SL_TYPE_COUNT] = {[SL_TYPE_U8] = 1, [SL_TYPE_I32] = 4};

// Little-endian reads at any alignment, inline: the interpreter uses them for every operand wider than a byte
static inline __attribute__((always_inline)) uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static inline __attribute__((always_inline)) int32_t rd32(const uint8_t *p) {
    return (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
}

static uint16_t crc16(const uint8_t *data, uint16_t length) {
    uint16_t crc = 0xFFFF;
    while (length--) {
        crc ^= (uint16_t)(*data++) << 8;
        for (uint8_t bit = 0; bit < 8; bit++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

// Size of an instruction's operand, or -1 for an unknown opcode
static int8_t operand_size(uint8_t op) {
    return op < SL_OP_LIMIT ? operand_plus_one[op] - 1 : -1;
}

static bool is_binary(uint8_t op) {
    return op >= SL_OP_ADD && op <= SL_OP_GE;
}

static uint16_t resolve_dim(uint8_t dim) {
    switch (dim) {
        case SL_DIM_LEDS:
            return RGB_MATRIX_LED_COUNT;
        case SL_DIM_ROWS:
            return MATRIX_ROWS;
        case SL_DIM_COLS:
            return MATRIX_COLS;
        default:
            return dim <= SL_DIM_MAX_CONST ? dim : 0;
    }
}

/*
 * Verification. The stack depth at each instruction is found by following every path from the handlers. A byte per
 * code byte holds the depth (with VERIFIED once its instruction is checked) or one of these. Newly reached
 * instructions wait on a short work list; when it's full, they're found again by a pass over the code. During a pass,
 * instructions reached ahead of it don't go on the list, as the pass gets to them anyway. So each instruction is
 * checked once, and passes are only needed for code with many branches waiting at once.
 */

#define NOT_START -2   // inside an instruction
#define NOT_REACHED -1 // an instruction no path has reached yet
#define VERIFIED 0x20  // added to the depth once the instruction is checked; depths stay below it
#define WORK_SIZE 32
#define NOT_SCANNING UINT16_MAX

_Static_assert(SL_STACK_SIZE < VERIFIED, "depths must stay below VERIFIED");

static int8_t depth_at[SUPERLUMI_MAX_IMAGE];

typedef struct {
    const uint8_t    *code;
    uint16_t          code_len;
    uint8_t           nglobals, nlocals, narrays;
    const sl_array_t *arrays;
    uint8_t           nwork;
    bool              overflowed; // some newly reached instructions didn't fit the work list
    uint16_t          scan;       // where a pass over the code is, or NOT_SCANNING
    uint16_t          work[WORK_SIZE];
} verify_t;

static sl_error_t reach(verify_t *v, uint16_t pc, int8_t depth) {
    if (pc >= v->code_len || depth_at[pc] == NOT_START) return SL_ERR_JUMP;
    if (depth_at[pc] == NOT_REACHED) {
        depth_at[pc] = depth;
        if (pc > v->scan) {
            // The pass gets to it
        } else if (v->nwork < WORK_SIZE) {
            v->work[v->nwork++] = pc;
        } else {
            v->overflowed = true;
        }
        return SL_OK;
    }
    return (depth_at[pc] & ~VERIFIED) == depth ? SL_OK : SL_ERR_STACK;
}

static sl_error_t verify_instruction(verify_t *v, uint16_t pc);

#ifdef SUPERLUMI_HOST_TEST
static uint32_t checks; // instructions verify_instruction() checked
static uint32_t passes; // passes over the code after the work list overflowed
#endif

static sl_error_t verify_code(verify_t *v, const uint16_t *entries) {
    // Instruction boundaries
    memset(depth_at, NOT_START, v->code_len);
    for (uint16_t pc = 0; pc < v->code_len;) {
        int8_t size = operand_size(v->code[pc]);
        if (size < 0 || pc + 1 + size > v->code_len) return SL_ERR_OPCODE;
        depth_at[pc] = NOT_REACHED;
        pc += 1 + size;
    }

    // Stack depths, from every handler along every path
    v->scan = NOT_SCANNING;
    for (uint8_t h = 0; h < SL_HANDLER_COUNT; h++) {
        if (entries[h] == SL_NO_HANDLER) continue;
        if (reach(v, entries[h], 0) != SL_OK) return SL_ERR_HANDLER;
    }
    for (;;) {
        while (v->nwork) {
            sl_error_t err = verify_instruction(v, v->work[--v->nwork]);
            if (err != SL_OK) return err;
        }
        if (!v->overflowed) return SL_OK;
        // Some reached instructions didn't fit the work list: find them
        v->overflowed = false;
#ifdef SUPERLUMI_HOST_TEST
        passes++;
#endif
        for (uint16_t pc = 0; pc < v->code_len; pc += 1 + operand_size(v->code[pc])) {
            if (depth_at[pc] >= 0 && depth_at[pc] < VERIFIED) {
                v->scan        = pc;
                sl_error_t err = verify_instruction(v, pc);
                if (err != SL_OK) return err;
            }
        }
        v->scan = NOT_SCANNING;
    }
}

static sl_error_t verify_instruction(verify_t *v, uint16_t pc) {
    // Can't happen: an instruction goes on the list once, and a pass skips what's ahead of it. Kept so a mistake there
    // costs time, not a wrong check.
    if (depth_at[pc] & VERIFIED) return SL_OK;
#ifdef SUPERLUMI_HOST_TEST
    checks++;
#endif
    int8_t depth = depth_at[pc];
    depth_at[pc] |= VERIFIED;
    uint8_t        op   = v->code[pc];
    const uint8_t *arg  = &v->code[pc + 1];
    uint16_t       next = pc + 1 + operand_size(op);
    int8_t         pops = 0, pushes = 0;
    bool           falls = true, jumps = false;
    int32_t        target = 0;

    switch (op) {
        case SL_OP_PUSH8:
        case SL_OP_PUSH16:
        case SL_OP_PUSH32:
            pushes = 1;
            break;
        case SL_OP_LOADG:
        case SL_OP_STOREG:
            if (arg[0] >= v->nglobals) return SL_ERR_OPERAND;
            if (op == SL_OP_LOADG)
                pushes = 1;
            else
                pops = 1;
            break;
        case SL_OP_LOADL:
        case SL_OP_STOREL:
        case SL_OP_TEEL:
        case SL_OP_ADDL:
            if (arg[0] >= v->nlocals) return SL_ERR_OPERAND;
            if (op == SL_OP_LOADL || op == SL_OP_TEEL) pushes = 1;
            if (op == SL_OP_STOREL || op == SL_OP_TEEL) pops = 1;
            break;
        case SL_OP_LOADA:
            if (arg[0] >= v->narrays) return SL_ERR_OPERAND;
            pops   = v->arrays[arg[0]].dims;
            pushes = 1;
            break;
        case SL_OP_STOREA:
            if (arg[0] >= v->narrays) return SL_ERR_OPERAND;
            pops = v->arrays[arg[0]].dims + 1;
            break;
        case SL_OP_VAR:
        case SL_OP_VARM:
            if (arg[0] >= SL_VAR_COUNT) return SL_ERR_OPERAND;
            pushes = 1;
            break;
        case SL_OP_CALL:
            if (arg[0] >= SL_FN_COUNT) return SL_ERR_OPERAND;
            pops   = fn_arity[arg[0]];
            pushes = 1;
            break;
        case SL_OP_JMP:
            falls  = false;
            jumps  = true;
            target = (int32_t)next + (int16_t)rd16(arg);
            break;
        case SL_OP_JZ:
        case SL_OP_JNZ:
        case SL_OP_JEQ:
        case SL_OP_JNE:
        case SL_OP_JLT:
        case SL_OP_JLE:
        case SL_OP_JGT:
        case SL_OP_JGE:
            pops   = op <= SL_OP_JNZ ? 1 : 2;
            jumps  = true;
            target = (int32_t)next + (int16_t)rd16(arg);
            break;
        case SL_OP_RET:
            if (depth != 0) return SL_ERR_STACK;
            falls = false;
            break;
        case SL_OP_RETV:
            if (depth != 1) return SL_ERR_STACK;
            falls = false;
            break;
        default:
            // Binary operators; unary ones, including those with a constant operand
            pops   = is_binary(op) ? 2 : 1;
            pushes = 1;
            break;
    }

    if (depth < pops) return SL_ERR_STACK;
    int8_t after = depth - pops + pushes;
    if (after > SL_STACK_SIZE) return SL_ERR_STACK;

    if (jumps) {
        if (target < 0 || target >= v->code_len) return SL_ERR_JUMP;
        sl_error_t err = reach(v, (uint16_t)target, after);
        if (err != SL_OK) return err;
    }
    if (falls) {
        if (next >= v->code_len) return SL_ERR_FALLOFF;
        sl_error_t err = reach(v, next, after);
        if (err != SL_OK) return err;
    }
    return SL_OK;
}

// Which key each LED belongs to. Some keyboards change g_led_config at run time, so this is redone whenever the
// script starts over
static void map_keys(void) {
    memset(led_row, NO_KEY, sizeof(led_row));
    for (uint8_t row = 0; row < MATRIX_ROWS; row++) {
        for (uint8_t col = 0; col < MATRIX_COLS; col++) {
            uint8_t led = g_led_config.matrix_co[row][col];
            if (led < RGB_MATRIX_LED_COUNT) {
                led_row[led] = row;
                led_col[led] = col;
            }
        }
    }
}

// What checking an image works out, for installing it
typedef struct {
    verify_t   v;
    uint16_t   entries[SL_HANDLER_COUNT];
    sl_array_t arrays[SL_MAX_ARRAYS];
    uint16_t   code_at;
} checked_t;

static sl_error_t check_image(const uint8_t *data, uint16_t length, checked_t *c) {
#ifdef SUPERLUMI_HOST_TEST
    checks = passes = 0;
#endif
    if (length < SL_HEADER_SIZE + 3 || length > SUPERLUMI_MAX_IMAGE) return SL_ERR_SIZE; // at least one instruction and the CRC
    if (data[0] != SL_MAGIC_0 || data[1] != SL_MAGIC_1 || data[2] != SL_VERSION) return SL_ERR_MAGIC;
    if (rd16(&data[6]) != length) return SL_ERR_SIZE;
    if (crc16(data, length - 2) != rd16(&data[length - 2])) return SL_ERR_CRC;

    verify_t *v = &c->v;
    memset(v, 0, sizeof(*v));
    v->arrays   = c->arrays;
    v->nglobals = data[3];
    v->nlocals  = data[4];
    v->narrays  = data[5];
    if (v->nglobals > SL_MAX_GLOBALS || v->nlocals > SL_MAX_LOCALS || v->narrays > SL_MAX_ARRAYS) return SL_ERR_LIMITS;

    for (uint8_t h = 0; h < SL_HANDLER_COUNT; h++) {
        c->entries[h] = rd16(&data[8 + 2 * h]);
    }

    uint32_t arrays_at = SL_HEADER_SIZE + 4u * v->nglobals;
    uint32_t pos       = arrays_at + 3u * v->narrays;
    if (pos + 2 >= length) return SL_ERR_SIZE; // no room for code

    // Array layout
    for (uint8_t a = 0; a < v->narrays; a++) {
        const uint8_t *p   = &data[arrays_at + 3u * a];
        sl_array_t    *arr = &c->arrays[a];
        if (p[0] >= SL_TYPE_COUNT || p[1] == SL_DIM_NONE) return SL_ERR_LIMITS;
        arr->type = p[0];
        arr->d1   = resolve_dim(p[1]);
        arr->d2   = p[2] == SL_DIM_NONE ? 1 : resolve_dim(p[2]);
        arr->dims = p[2] == SL_DIM_NONE ? 1 : 2;
        if (arr->d1 == 0 || arr->d2 == 0) return SL_ERR_LIMITS;
    }
    // Word arrays first, so every word is aligned and read directly; then byte arrays. Offsets count elements of the
    // array's own type.
    uint32_t arena_used = 0;
    for (uint8_t pass = 0; pass < 2; pass++) {
        uint8_t type = pass == 0 ? SL_TYPE_I32 : SL_TYPE_U8;
        for (uint8_t a = 0; a < v->narrays; a++) {
            sl_array_t *arr = &c->arrays[a];
            if (arr->type != type) continue;
            arr->offset = (uint16_t)(arena_used / type_size[type]);
            arena_used += (uint32_t)arr->d1 * arr->d2 * type_size[type];
            if (arena_used > SUPERLUMI_ARENA_SIZE) return SL_ERR_LIMITS;
        }
    }

    v->code_len = (uint16_t)(length - 2 - pos);
    v->code     = &data[pos];
    c->code_at  = (uint16_t)pos;
    return verify_code(v, c->entries);
}

sl_error_t sl_check(const uint8_t *data, uint16_t length) {
    checked_t c;
    return check_image(data, length, &c);
}

sl_error_t sl_load(const uint8_t *data, uint16_t length) {
    checked_t  c;
    sl_error_t err = check_image(data, length, &c);
    if (err != SL_OK) return err;

    // Valid: make it the running script
    memcpy(image, data, length);
    image_len = length;
    code      = &image[c.code_at];
    nglobals  = c.v.nglobals;
    nlocals   = c.v.nlocals;
    memcpy(handlers, c.entries, sizeof(handlers));
    memcpy(arrays, c.arrays, sizeof(sl_array_t) * c.v.narrays);
    // The script starts over with the next frame, so dt counts from then
    pending_init  = true;
    paused        = false;
    step          = STEP_IDLE;
    runtime_error = SL_OK;
    return SL_OK;
}

void sl_hide_keys(const matrix_row_t *keys) {
    hidden_keys = keys;
}

void sl_unload(void) {
    image_len = 0;
}

bool sl_is_loaded(void) {
    return image_len != 0;
}

const uint8_t *sl_image(uint16_t *length) {
    *length = image_len;
    return image;
}

sl_error_t sl_runtime_error(void) {
    return runtime_error;
}

/*
 * Execution
 */

// The element's index in the arena, counted in elements of the array's type; false if out of range
static inline __attribute__((always_inline)) bool array_index(const sl_array_t *arr, int32_t i, int32_t j, uint32_t *index) {
    if ((uint32_t)i >= arr->d1 || (uint32_t)j >= arr->d2) return false;
    *index = arr->offset + (uint32_t)i * arr->d2 + (uint32_t)j;
    return true;
}

static inline __attribute__((always_inline)) int32_t array_read(const sl_array_t *arr, int32_t i, int32_t j) {
    uint32_t index;
    if (!array_index(arr, i, j, &index)) return 0;
    return arr->type == SL_TYPE_U8 ? arena_bytes[index] : arena[index];
}

static inline __attribute__((always_inline)) void array_write(const sl_array_t *arr, int32_t i, int32_t j, int32_t value) {
    uint32_t index;
    if (!array_index(arr, i, j, &index)) return;
    if (arr->type == SL_TYPE_U8) {
        arena_bytes[index] = (uint8_t)value;
    } else {
        arena[index] = value;
    }
}

// Forced inline: run() has other optimisation options (its label alignment), so GCC wouldn't inline them otherwise
static inline __attribute__((always_inline)) bool led_valid(int32_t i) {
    return i >= 0 && i < RGB_MATRIX_LED_COUNT;
}

// What the built-ins handled by call() cost beyond their call instruction, in plain instructions (as measured on the
// R87 Pro's Cortex-M3: about 45 cycles each), so a slice takes about as long whatever a script calls. pow is for a
// fractional exponent, or a negative or large whole one; a whole one from 0 to POW_WHOLE_MAX costs POW_WHOLE_COST. In RAM: read on every call, and every flash read waits.
// clang-format off
static uint8_t fn_cost[SL_FN_COUNT] __attribute__((section(".data.sl_fn_cost"))) = {
    [SL_FN_RAND] = 3, [SL_FN_LED_FLAGS] = 3, [SL_FN_MATRIX_LED] = 4, [SL_FN_KEY_DOWN] = 4, [SL_FN_DIV] = 9,
    [SL_FN_SIN] = 4, [SL_FN_COS] = 5, [SL_FN_SQRT] = 9, [SL_FN_POW] = 29, [SL_FN_DIST] = 10, [SL_FN_LERP] = 4,
    [SL_FN_ROUND] = 3, [SL_FN_HSV] = 8, [SL_FN_RGB] = 5, [SL_FN_ATAN2] = 9, [SL_FN_RGB_RAW] = 5,
};
// clang-format on
#define POW_WHOLE_COST 5
#define POW_WHOLE_MAX 16
// What starting a handler call costs beyond its instructions, likewise
#define CALL_COST 9

static inline __attribute__((always_inline)) bool hit_valid(int32_t j) {
    return j >= 0 && j < hits.count;
}

/*
 * 16.16 fixed point: 65536 is 1.0. Scripts compute in it; these do the maths that needs more than integer operations.
 */

#define FIX_ONE 65536

static inline __attribute__((always_inline)) int32_t fix_sat(int64_t v) {
    return v > INT32_MAX ? INT32_MAX : (v < INT32_MIN ? INT32_MIN : (int32_t)v);
}

static inline __attribute__((always_inline)) int32_t fix_mul(int32_t a, int32_t b) {
    return fix_sat(((int64_t)a * b) >> 16);
}

static int32_t fix_div(int32_t a, int32_t b) {
    return b ? fix_sat(((int64_t)a * FIX_ONE) / b) : 0;
}

// The language's * and / wrap, as + and - do, and as multiplying by a whole number does: a script gets the same
// answer however the compiler built the calculation. The built-in functions saturate (fix_mul, fix_div).
static inline __attribute__((always_inline)) int32_t wrap_mul(int32_t a, int32_t b) {
    return (int32_t)(uint32_t)(((int64_t)a * b) >> 16);
}

static int32_t wrap_div(int32_t a, int32_t b) {
    return b ? (int32_t)(uint32_t)(((int64_t)a * FIX_ONE) / b) : 0;
}

// ceil(16 * sqrt(t + 1)) for t = 16..63: Newton's method starts from it, at most 5% above the root
static const uint8_t sqrt_start[48] = {66, 68, 70, 72, 74, 76, 77, 79, 80, 82, 84, 85, 87, 88, 90, 91, 92, 94, 95, 96, 98, 99, 100, 102, 103, 104, 105, 107, 108, 109, 110, 111, 112, 114, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 126, 127, 128};

// floor(sqrt(v)) by Newton's method on the hardware divider. It starts at or above the root, where every step moves
// down until the next would not; from within 5%, that takes two to four divisions.
static uint32_t isqrt32(uint32_t v) {
    if (v < 16) return v == 0 ? 0 : (v < 4 ? 1 : (v < 9 ? 2 : 3));
    uint32_t e = (31 - __builtin_clz(v)) & ~1u; // v >> (e - 4) is 16..63
    uint32_t r = (((uint32_t)sqrt_start[(v >> (e - 4)) - 16] << (e / 2)) + 63) >> 6;
    for (;;) {
        uint32_t next = (r + v / r) >> 1;
        if (next >= r) return r;
        r = next;
    }
}

// floor(sqrt(v)) for v below 2^63 (so the check r * r can't overflow). The root of v scaled down by 4^k to fit 32 bits
// gives the high bits, q << k; one Newton step from there, e / (2 * (q << k)) with e = v - (q << k)^2, lands on the
// root or 1 above it.
static uint32_t isqrt64(uint64_t v) {
    if (!(v >> 32)) return isqrt32((uint32_t)v);
    uint32_t shift = (64 - __builtin_clzll(v) - 31) / 2; // v >> 2 * shift fits 32 bits, so q is at least 2^15
    uint32_t q     = isqrt32((uint32_t)(v >> 2 * shift));
    uint64_t low   = (uint64_t)q << shift;
    uint64_t e     = (v - low * low) >> shift; // e / 2^k: the division by 2 * q gives the same step
    // Only values from 2^62 up need the slow 64-bit division
    uint64_t r = low + (e >> 32 ? e / (2 * q) : (uint32_t)e / (2 * q));
    return (uint32_t)(r * r > v ? r - 1 : r);
}

// a in radians; 64 bits so cos() can add π/2 without overflowing
static int32_t fix_sin(int64_t a) {
    uint16_t angle = (uint16_t)((a * 683565276) >> 32); // a / 2π, as a 16-bit turn
    return sin16(angle) * 2;
}

// log2 of a positive value
static int32_t fix_log2(int32_t a) {
    int8_t msb = 30;
    while (!(a & ((int32_t)1 << msb)))
        msb--;
    int32_t  result = (int32_t)(msb - 16) * FIX_ONE;
    uint64_t z      = ((uint64_t)a << 30) >> msb; // in [1, 2) as 2.30
    for (int8_t bit = 15; bit >= 0; bit--) {
        z = (z * z) >> 30;
        if (z >= ((uint64_t)2 << 30)) {
            z >>= 1;
            result += (int32_t)1 << bit;
        }
    }
    return result;
}

static int32_t fix_exp2(int32_t a) {
    // 2^(2^-k) for k = 1..16, as 2.30
    static const uint32_t steps[16] = {1518500250, 1276901417, 1170923762, 1121280436, 1097253708, 1085434106, 1079572136, 1076653033, 1075196443, 1074468888, 1074105294, 1073923544, 1073832680, 1073787251, 1073764537, 1073753181};
    int32_t               whole     = a >> 16;
    uint64_t              r         = (uint64_t)1 << 30;
    for (uint8_t k = 0; k < 16; k++) {
        if (a & (0x8000 >> k)) r = (r * steps[k]) >> 30;
    }
    // r is 2^fraction as 2.30; scale to 16.16 and by 2^whole
    int32_t shift = whole - 14;
    if (shift >= 0) return shift > 16 ? INT32_MAX : fix_sat((int64_t)(r << shift));
    return shift < -40 ? 0 : (int32_t)(r >> -shift);
}

// A 16.16 number to a whole power, by squaring
static int32_t fix_powi(int32_t base, uint32_t e) {
    int32_t result = FIX_ONE;
    while (e) {
        if (e & 1) result = fix_mul(result, base);
        e >>= 1;
        if (e) base = fix_mul(base, base);
    }
    return result;
}

static int32_t fix_pow(int32_t a, int32_t b) {
    if (!(b & 0xFFFF)) {
        // A whole exponent, so negative bases work too
        int32_t  n = b >> 16;
        uint32_t e = n < 0 ? -(uint32_t)n : (uint32_t)n;
        if (n >= 0) return fix_powi(a, e);
        if (a == 0) return 0; // like division by zero
        // A negative one squares the reciprocal for a base between -1 and 1, and otherwise divides at the end: either
        // way the squaring works on values of 1 and up, which keep their precision. A power too large for 16.16 has a
        // reciprocal too small for it; squaring the reciprocal gets that right
        if (a > -FIX_ONE && a < FIX_ONE) return fix_powi(fix_div(FIX_ONE, a), e);
        int32_t power = fix_powi(a, e);
        return power == INT32_MAX || power == INT32_MIN ? fix_powi(fix_div(FIX_ONE, a), e) : fix_div(FIX_ONE, power);
    }
    if (a <= 0) return 0;
    return fix_exp2(fix_mul(b, fix_log2(a)));
}

// Half away from zero
static int32_t fix_round(int32_t a) {
    int64_t m = ((a < 0 ? -(int64_t)a : a) + FIX_ONE / 2) & ~(int64_t)0xFFFF;
    return fix_sat(a < 0 ? -m : m);
}

// A 0..255 channel from a fixed-point value, rounded and clamped like LumiScript's clamp_u8()
static uint8_t fix_channel(int32_t v) {
    if (v <= 0) return 0;
    if (v >= 255 * FIX_ONE) return 255;
    return (uint8_t)((v + FIX_ONE / 2) >> 16);
}

static int32_t fix_rgb(int32_t r, int32_t g, int32_t b) {
    return ((int32_t)fix_channel(r) << 16) | ((int32_t)fix_channel(g) << 8) | fix_channel(b);
}

// LumiScript's hsv(): h in degrees, s and v 0..100
static int32_t fix_hsv(int32_t h, int32_t s, int32_t v) {
    const int32_t full = 360 * FIX_ONE;
    h %= full;
    if (h < 0) h += full;
    s = s < 0 ? 0 : (s > 100 * FIX_ONE ? 100 * FIX_ONE : s);
    v = v < 0 ? 0 : (v > 100 * FIX_ONE ? 100 * FIX_ONE : v);
    s /= 100;
    v /= 100;
    int32_t c  = fix_mul(v, s);
    int32_t hh = h / 60;
    int32_t m2 = hh % (2 * FIX_ONE) - FIX_ONE;
    int32_t x  = fix_mul(c, FIX_ONE - (m2 < 0 ? -m2 : m2));
    int32_t m  = v - c;
    int32_t r = 0, g = 0, b = 0;
    switch (hh >> 16) {
        case 0:
            r = c;
            g = x;
            break;
        case 1:
            r = x;
            g = c;
            break;
        case 2:
            g = c;
            b = x;
            break;
        case 3:
            g = x;
            b = c;
            break;
        case 4:
            r = x;
            b = c;
            break;
        default:
            r = c;
            b = x;
            break;
    }
    return fix_rgb((r + m) * 255, (g + m) * 255, (b + m) * 255);
}

// Whether the key of an LED is held down
static bool key_down(int32_t led) {
    return led_valid(led) && led_row[led] != NO_KEY && (keys_held[led_row[led]] >> led_col[led]) & 1;
}

// atan2(y, x) in radians, -π..π, within about 0.004
static int32_t fix_atan2(int32_t y, int32_t x) {
    if (x == 0 && y == 0) return 0;
    int64_t ax = x < 0 ? -(int64_t)x : x, ay = y < 0 ? -(int64_t)y : y;
    bool    steep = ay > ax;
    int64_t z     = steep ? (ax << 16) / ay : (ay << 16) / ax;             // 0..1
    int64_t a     = (z * (51472 + ((17891 * (FIX_ONE - z)) >> 16))) >> 16; // z * (π/4 + 0.273 * (1 - z))
    if (steep) a = 102944 - a;                                             // π/2 - a
    if (x < 0) a = 205887 - a;                                             // π - a
    return (int32_t)(y < 0 ? -a : a);
}

// a points at the first argument; returns the call's value
// Not inlined: inside run() it would cost the interpreter registers on every instruction
static __attribute__((noinline)) int32_t call(uint8_t fn, const int32_t *a) {
    switch (fn) {
        case SL_FN_RAND:
            return random16(); // 0 up to 1, as 16.16
        case SL_FN_LED_FLAGS:
            return led_valid(a[0]) ? g_led_config.flags[a[0]] : 0;
        case SL_FN_MATRIX_LED:
            if (a[0] < 0 || a[0] >= MATRIX_ROWS || a[1] < 0 || a[1] >= MATRIX_COLS) return -1;
            return g_led_config.matrix_co[a[0]][a[1]] == NO_LED ? -1 : g_led_config.matrix_co[a[0]][a[1]];
        case SL_FN_KEY_DOWN:
            return key_down(a[0]);
        case SL_FN_DIV:
            return wrap_div(a[0], a[1]);
        case SL_FN_SIN:
            return fix_sin(a[0]);
        case SL_FN_COS:
            return fix_sin((int64_t)a[0] + 102944); // + π/2
        case SL_FN_SQRT:
            return a[0] > 0 ? (int32_t)isqrt64((uint64_t)a[0] << 16) : 0;
        case SL_FN_POW:
            return fix_pow(a[0], a[1]);
        case SL_FN_DIST: {
            int64_t  dx = (int64_t)a[0] - a[2], dy = (int64_t)a[1] - a[3];
            uint64_t ux = dx < 0 ? -dx : dx, uy = dy < 0 ? -dy : dy;
            if (ux >= ((uint64_t)1 << 31) || uy >= ((uint64_t)1 << 31)) return INT32_MAX; // further than 32768
            return fix_sat(isqrt64(ux * ux + uy * uy));
        }
        case SL_FN_LERP:
            return fix_sat((int64_t)a[0] + ((((int64_t)a[1] - a[0]) * a[2]) >> 16)); // |b - a| < 2^32, |t| <= 2^31
        case SL_FN_ROUND:
            return fix_round(a[0]);
        case SL_FN_HSV:
            return fix_hsv(a[0], a[1], a[2]);
        case SL_FN_RGB:
            return fix_rgb(a[0], a[1], a[2]);
        case SL_FN_RGB_RAW:
            return fix_rgb(a[0], a[1], a[2]) | SL_COLOR_RAW;
        case SL_FN_ATAN2:
            return fix_atan2(a[0], a[1]);
    }
    return 0; // the rest run in the interpreter itself (see builtins in run()); the verifier rejects others
}

// Runs a handler from pc, or resumes the paused one (pc RESUME), on budget instructions; returns its value, or 0 if it
// returns none. When the budget runs out the call pauses: paused is set, and the caller resumes it or gives up.
// Every instruction's code starts on an 8-byte boundary. With the flash's wait states, where a jump lands decides how
// soon its code arrives: without it, a plain instruction takes about 15% longer on the R87 Pro.
__attribute__((optimize("align-labels=8"))) static int32_t run(uint16_t pc) {
    int32_t stack[SL_STACK_SIZE];
    int32_t locals[SL_MAX_LOCALS];

    // The verifier guarantees operands, jumps and stack depths are valid on every path. The instruction pointer, the
    // top of the stack and the budget stay in locals, so the compiler can keep them in registers. Every instruction
    // steps over its own operand and jumps to the next one's code through a table kept in RAM, which is cheaper than a
    // switch on the Cortex-M3 (no bounds check, no table read from flash). With -Os, GCC merges these jumps into one
    // that every instruction branches to; building run() for speed to keep them apart measured slower on the R87 Pro.
    // In RAM: GCC would move a table it never writes to flash, where every read waits for the flash
    static void *dispatch[SL_OP_LIMIT] __attribute__((section(".data.sl_dispatch"))) = {
        [0 ... SL_OP_LIMIT - 1] = &&op_invalid,
        [SL_OP_PUSH8]           = &&op_push8,
        [SL_OP_PUSH16]          = &&op_push16,
        [SL_OP_PUSH32]          = &&op_push32,
        [SL_OP_LOADG]           = &&op_loadg,
        [SL_OP_STOREG]          = &&op_storeg,
        [SL_OP_LOADL]           = &&op_loadl,
        [SL_OP_STOREL]          = &&op_storel,
        [SL_OP_LOADA]           = &&op_loada,
        [SL_OP_STOREA]          = &&op_storea,
        [SL_OP_VAR]             = &&op_var,
        [SL_OP_CALL]            = &&op_call,
        [SL_OP_ADD]             = &&op_add,
        [SL_OP_SUB]             = &&op_sub,
        [SL_OP_MUL]             = &&op_mul,
        [SL_OP_DIV]             = &&op_div,
        [SL_OP_MOD]             = &&op_mod,
        [SL_OP_AND]             = &&op_and,
        [SL_OP_SHL]             = &&op_shl,
        [SL_OP_SHR]             = &&op_shr,
        [SL_OP_EQ]              = &&op_eq,
        [SL_OP_NE]              = &&op_ne,
        [SL_OP_LT]              = &&op_lt,
        [SL_OP_LE]              = &&op_le,
        [SL_OP_GT]              = &&op_gt,
        [SL_OP_GE]              = &&op_ge,
        [SL_OP_NEG]             = &&op_neg,
        [SL_OP_LNOT]            = &&op_lnot,
        [SL_OP_BOOL]            = &&op_bool,
        [SL_OP_JMP]             = &&op_jmp,
        [SL_OP_JZ]              = &&op_jz,
        [SL_OP_JNZ]             = &&op_jnz,
        [SL_OP_RET]             = &&op_ret,
        [SL_OP_RETV]            = &&op_retv,
        [SL_OP_TEEL]            = &&op_teel,
        [SL_OP_VARM]            = &&op_varm,
        [SL_OP_ADDL]            = &&op_addl,
        [SL_OP_JEQ]             = &&op_jeq,
        [SL_OP_JNE]             = &&op_jne,
        [SL_OP_JLT]             = &&op_jlt,
        [SL_OP_JLE]             = &&op_jle,
        [SL_OP_JGT]             = &&op_jgt,
        [SL_OP_JGE]             = &&op_jge,
        [SL_OP_ADDI]            = &&op_addi,
        [SL_OP_MULI]            = &&op_muli,
        [SL_OP_FMULI]           = &&op_fmuli,
        [SL_OP_ANDI]            = &&op_andi,
        [SL_OP_SHLI]            = &&op_shli,
        [SL_OP_SHRI]            = &&op_shri,
    };
    // Built-in functions cheap enough to run in the interpreter itself; the rest go through call(), whose general
    // argument handling costs more than what these do
    static void *builtins[SL_FN_COUNT] __attribute__((section(".data.sl_builtins"))) = {
        [0 ... SL_FN_COUNT - 1] = &&fn_general, [SL_FN_ABS] = &&fn_abs, [SL_FN_MIN] = &&fn_min, [SL_FN_MAX] = &&fn_max, [SL_FN_CLAMP] = &&fn_clamp, [SL_FN_LED_X] = &&fn_led_x, [SL_FN_LED_Y] = &&fn_led_y, [SL_FN_HIT_X] = &&fn_hit_x, [SL_FN_HIT_Y] = &&fn_hit_y, [SL_FN_HIT_INDEX] = &&fn_hit_index, [SL_FN_HIT_TICK] = &&fn_hit_tick, [SL_FN_MUL] = &&fn_mul,
    };
    const uint8_t *ip;
    int32_t       *top; // the next free slot
    if (pc == RESUME) {
        paused = false;
        memcpy(stack, paused_stack, paused_depth * sizeof(int32_t));
        memcpy(locals, paused_locals, nlocals * sizeof(int32_t));
        ip  = paused_ip;
        top = stack + paused_depth;
    } else {
        memset(locals, 0, nlocals * sizeof(int32_t));
        ip  = &code[pc];
        top = stack;
    }
    uint32_t budget_left = budget;
    int32_t  result      = 0;
    int32_t  a, b;

#define NEXT()                        \
    do {                              \
        if (!budget_left) goto spent; \
        budget_left--;                \
        goto *dispatch[*ip++];        \
    } while (0)
#define BINARY(expr)   \
    top--;             \
    a       = top[-1]; \
    b       = top[0];  \
    top[-1] = (expr);  \
    NEXT()

    NEXT();

op_push8:
    *top++ = (int8_t)ip[0];
    ip += 1;
    NEXT();
op_push16:
    *top++ = (int16_t)rd16(ip);
    ip += 2;
    NEXT();
op_push32:
    *top++ = rd32(ip);
    ip += 4;
    NEXT();
op_loadg:
    *top++ = globals[*ip++];
    NEXT();
op_storeg:
    globals[*ip++] = *--top;
    NEXT();
op_loadl:
    *top++ = locals[*ip++];
    NEXT();
op_storel:
    locals[*ip++] = *--top;
    NEXT();
op_teel:
    locals[*ip++] = top[-1];
    NEXT();
op_varm:
    *top++ = (int32_t)((uint32_t)vars[ip[0]] * (uint32_t)rd32(&ip[1]));
    ip += 5;
    NEXT();
op_addl:
    locals[ip[0]] = (int32_t)((uint32_t)locals[ip[0]] + (uint32_t)rd32(&ip[1]));
    ip += 5;
    NEXT();
op_loada:
    {
        const sl_array_t *arr = &arrays[*ip++];
        int32_t           j   = 0;
        if (arr->dims == 2) j = *--top;
        top[-1] = array_read(arr, top[-1], j);
        NEXT();
    }
op_storea:
    {
        const sl_array_t *arr   = &arrays[*ip++];
        int32_t           value = *--top;
        int32_t           j     = 0;
        if (arr->dims == 2) j = *--top;
        array_write(arr, *--top, j, value);
        NEXT();
    }
op_var:
    *top++ = vars[*ip++];
    NEXT();
op_call:
    goto *builtins[*ip++];
op_add:
    BINARY((int32_t)((uint32_t)a + (uint32_t)b));
op_sub:
    BINARY((int32_t)((uint32_t)a - (uint32_t)b));
op_mul:
    BINARY((int32_t)((uint32_t)a * (uint32_t)b));
op_div:
    // As on Cortex-M with division-by-zero traps off; INT32_MIN / -1 stays INT32_MIN
    BINARY(b == 0 ? 0 : (a == INT32_MIN && b == -1) ? INT32_MIN : a / b);
op_mod:
    BINARY(b == 0 || (a == INT32_MIN && b == -1) ? 0 : a % b);
op_and:
    BINARY(a & b);
op_shl:
    BINARY((int32_t)((uint32_t)a << (b & 31)));
op_shr:
    BINARY(a >> (b & 31));
op_eq:
    BINARY(a == b);
op_ne:
    BINARY(a != b);
op_lt:
    BINARY(a < b);
op_le:
    BINARY(a <= b);
op_gt:
    BINARY(a > b);
op_ge:
    BINARY(a >= b);
op_neg:
    top[-1] = (int32_t)(0u - (uint32_t)top[-1]);
    NEXT();
op_lnot:
    top[-1] = !top[-1];
    NEXT();
op_bool:
    top[-1] = top[-1] != 0;
    NEXT();

    // Jumps are relative to the end of the instruction
op_jmp:
    ip += 2 + (int16_t)rd16(ip);
    NEXT();
op_jz:
    ip += 2 + (*--top ? 0 : (int16_t)rd16(ip));
    NEXT();
op_jnz:
    ip += 2 + (*--top ? (int16_t)rd16(ip) : 0);
    NEXT();
#define COMPARE_JUMP(cmp)                    \
    top -= 2;                                \
    ip += 2 + (cmp ? (int16_t)rd16(ip) : 0); \
    NEXT()
op_jeq:
    COMPARE_JUMP(top[0] == top[1]);
op_jne:
    COMPARE_JUMP(top[0] != top[1]);
op_jlt:
    COMPARE_JUMP(top[0] < top[1]);
op_jle:
    COMPARE_JUMP(top[0] <= top[1]);
op_jgt:
    COMPARE_JUMP(top[0] > top[1]);
op_jge:
    COMPARE_JUMP(top[0] >= top[1]);
#undef COMPARE_JUMP

op_addi:
    top[-1] = (int32_t)((uint32_t)top[-1] + (uint32_t)rd32(ip));
    ip += 4;
    NEXT();
op_muli:
    top[-1] = (int32_t)((uint32_t)top[-1] * (uint32_t)rd32(ip));
    ip += 4;
    NEXT();
op_fmuli:
    top[-1] = wrap_mul(top[-1], rd32(ip));
    ip += 4;
    NEXT();
op_andi:
    top[-1] &= rd32(ip);
    ip += 4;
    NEXT();
op_shli:
    top[-1] = (int32_t)((uint32_t)top[-1] << (*ip++ & 31));
    NEXT();
op_shri:
    top[-1] >>= *ip++ & 31;
    NEXT();

op_retv:
    result = top[-1];
    // fall through
op_ret:
    budget = budget_left;
    return result;
op_invalid: // the verifier rejects unknown opcodes
    budget = budget_left;
    return 0;

    // Built-in functions; after the instructions, so the common instructions' code stays close together in flash. Each
    // takes exactly fn_arity[fn] values and leaves one, as the verifier assumes (test_inline_builtins_match_arity).
fn_general:
    {
        uint8_t fn = ip[-1];
        top -= fn_arity[fn];
        uint8_t cost = fn == SL_FN_POW && (uint32_t)top[1] <= (POW_WHOLE_MAX << 16) && !(top[1] & 0xFFFF) ? POW_WHOLE_COST : fn_cost[fn];
        if (budget_left > cost) {
            budget_left -= cost;
        } else {
            overrun     = cost - budget_left; // the next instruction pauses
            budget_left = 0;
        }
        *top = call(fn, top);
        top++;
        NEXT();
    }
fn_abs:
    a       = top[-1];
    top[-1] = a < 0 && a != INT32_MIN ? -a : a;
    NEXT();
fn_min:
    BINARY(a < b ? a : b);
fn_max:
    BINARY(a > b ? a : b);
fn_clamp: // like LumiScript: raised to lo, then lowered to hi, so hi wins when lo > hi
    top -= 2;
    a       = top[-1] < top[0] ? top[0] : top[-1];
    top[-1] = a > top[1] ? top[1] : a;
    NEXT();
fn_led_x:
    a       = top[-1];
    top[-1] = led_valid(a) ? g_led_config.point[a].x : 0;
    NEXT();
fn_led_y:
    a       = top[-1];
    top[-1] = led_valid(a) ? g_led_config.point[a].y : 0;
    NEXT();
fn_hit_x:
    a       = top[-1];
    top[-1] = hit_valid(a) ? hits.x[a] : 0;
    NEXT();
fn_hit_y:
    a       = top[-1];
    top[-1] = hit_valid(a) ? hits.y[a] : 0;
    NEXT();
fn_hit_index:
    a       = top[-1];
    top[-1] = hit_valid(a) ? hits.index[a] : 0;
    NEXT();
fn_hit_tick:
    a       = top[-1];
    top[-1] = hit_valid(a) ? hits.tick[a] : 0;
    NEXT();
fn_mul:
    BINARY(wrap_mul(a, b));

#undef NEXT
#undef BINARY
spent: // before the instruction at ip
    paused       = true;
    paused_ip    = ip;
    paused_depth = (uint8_t)(top - stack);
    memcpy(paused_stack, stack, paused_depth * sizeof(int32_t));
    memcpy(paused_locals, locals, nlocals * sizeof(int32_t));
    budget = 0;
    return 0;
}

static bool is_raw(uint8_t led) {
    return raw_colors[led / 8] & (1 << (led % 8));
}

// Draws an LED in a colour as QMK's hsv_to_rgb() would: the brightness setting first, then the brightness curve
// (CIE1931_CURVE) on the brightest channel, with the others scaled alike to keep the hue. A raw colour skips the curve,
// as effects that set their channels directly do.
static void draw(uint8_t led, uint8_t r, uint8_t g, uint8_t b, bool raw) {
    uint16_t scale = rgb_matrix_config.hsv.v + 1;
    r              = (uint8_t)((r * scale) >> 8);
    g              = (uint8_t)((g * scale) >> 8);
    b              = (uint8_t)((b * scale) >> 8);
#ifdef USE_CIE1931_CURVE
    uint8_t top = r > g ? (r > b ? r : b) : (g > b ? g : b);
    if (top && !raw) {
        uint8_t curved = pgm_read_byte(&CIE1931_CURVE[top]);
        r              = (uint8_t)((r * curved + top / 2) / top);
        g              = (uint8_t)((g * curved + top / 2) / top);
        b              = (uint8_t)((b * curved + top / 2) / top);
    }
#endif
    rgb_matrix_set_color(led, r, g, b);
}

// After loading, or whenever the effect starts over: variables back to their starting values (arrays to 0; the
// script's init sets any others), the LEDs dark, no time passed, and the next frame starts with init
static void start_over(void) {
    map_keys();
    for (uint8_t g = 0; g < nglobals; g++) {
        globals[g] = rd32(&image[SL_HEADER_SIZE + 4u * g]);
    }
    memset(arena, 0, sizeof(arena));
    memset(colors, 0, sizeof(colors));
    memset(raw_colors, 0, sizeof(raw_colors));
    hits_taken       = hits_last; // only the presses this frame took are new to the script, not those under another effect
    last_frame_timer = g_rgb_timer;
    pending_init     = false;
    paused           = false;
    step             = STEP_IDLE;
    need_init        = true;
}

// The keys, settings and keyboard values as the frame starts
void sl_take_keys(void) {
    for (uint8_t row = 0; row < MATRIX_ROWS; row++) {
        keys_taken[row] = matrix_get_row(row) & ~(hidden_keys ? hidden_keys[row] : 0);
    }
    // A script's frame can outlast the RGB matrix's: the hits add up until it starts its next one
    hits_taken = hits_taken + hits_noted > 255 ? 255 : hits_taken + hits_noted;
    hits_last  = hits_noted;
    hits_noted = 0;
}

void sl_note_hit(void) {
    if (hits_noted < 255) hits_noted++;
}

#ifdef PQP_ENABLE
static uint8_t host_values[4];

void sl_host_values(const uint8_t values[4]) {
    memcpy(host_values, values, sizeof(host_values));
}

void sl_read_leds(uint8_t start, uint8_t count, uint8_t *out) {
    memcpy(out, &colors[start], count * sizeof(colors[0]));
}
#endif

static void take_inputs(void) {
#ifdef PQP_ENABLE
    for (unsigned i = 0; i < 4; ++i) vars[SL_VAR_HOST0 + i] = host_values[i];
#endif
    hits = g_last_hit_tracker;
    memcpy(keys_held, keys_taken, sizeof(keys_held));
    vars[SL_VAR_SPEED] = rgb_matrix_config.speed;
    vars[SL_VAR_HUE]   = rgb_matrix_config.hsv.h;
    vars[SL_VAR_SAT]   = rgb_matrix_config.hsv.s;
    vars[SL_VAR_LEDS]  = RGB_MATRIX_LED_COUNT;
    vars[SL_VAR_ROWS]  = MATRIX_ROWS;
    vars[SL_VAR_COLS]  = MATRIX_COLS;
    vars[SL_VAR_CX]    = k_rgb_matrix_center.x;
    vars[SL_VAR_CY]    = k_rgb_matrix_center.y;
    vars[SL_VAR_HITS]  = hits.count;
    // The newest hits are the last ones
    vars[SL_VAR_NEW_HITS] = hits_taken < hits.count ? hits_taken : hits.count;
    hits_taken            = 0;
}

static void end_frame(void) {
    step = STEP_IDLE;
#ifdef SUPERLUMI_HOST_TEST
    if (frame_ops > peak_ops) peak_ops = frame_ops;
#endif
}

// Moves the frame on to its next handler call: init, update, then render for each of its LEDs the flags let through
static void next_step(void) {
    switch (step) {
        case STEP_INIT:
            step = STEP_UPDATE;
            if (handlers[SL_HANDLER_UPDATE] != SL_NO_HANDLER) return;
            // fall through
        case STEP_UPDATE:
            step     = STEP_RENDER;
            step_led = handlers[SL_HANDLER_RENDER] != SL_NO_HANDLER ? 0 : RGB_MATRIX_LED_COUNT;
            break;
        case STEP_RENDER:
            step_led++;
            break;
        case STEP_IDLE:
            return;
    }
    while (step_led < RGB_MATRIX_LED_COUNT && !HAS_ANY_FLAGS(g_led_config.flags[step_led], rgb_matrix_config.flags)) {
        step_led++;
    }
    if (step_led >= RGB_MATRIX_LED_COUNT) end_frame();
}

// The longest frame gap scripts see, in milliseconds: 16.16 can't hold more than 32767, and decay that jumps by more
// than a second at once looks no different
#define MAX_DT 1000

static void begin_frame(void) {
    uint32_t elapsed = g_rgb_timer - last_frame_timer;
    last_frame_timer = g_rgb_timer;
    frame_ops        = 0;
    take_inputs();
    vars[SL_VAR_DT] = elapsed > MAX_DT ? MAX_DT : (int32_t)elapsed;
    step            = STEP_INIT;
    if (!need_init || handlers[SL_HANDLER_INIT] == SL_NO_HANDLER) next_step();
    need_init = false;
}

// The frame ran out of SUPERLUMI_MAX_OPS instructions: it ends here, and the LEDs it hadn't rendered go dark
static void give_up(void) {
    bool in_init  = step == STEP_INIT;
    paused        = false;
    runtime_error = SL_ERR_BUDGET;
    uint8_t from  = step == STEP_RENDER ? step_led : 0;
    memset(&colors[from], 0, sizeof(colors[0]) * (RGB_MATRIX_LED_COUNT - from)); // black, raw or not
    end_frame();
    // An init that ran out left the globals half set: the next frame starts over, init and all, from no time passed
    if (in_init) pending_init = true;
}

// Runs the frame on for at most one slice: slice_ops instructions, costs included, give or take what a costly built-in
// at its end costs beyond them
static void run_slice(void) {
    uint32_t ran = 0;
    while (step != STEP_IDLE && ran < slice_ops) {
        if (!paused) {
            // A call that can't start in what's left of the slice starts the next one
            if (ran && ran + CALL_COST >= slice_ops) break;
            ran += CALL_COST;
            frame_ops += CALL_COST;
        }
        uint32_t slice_left = ran < slice_ops ? slice_ops - ran : 0;
        // A call's costs can take frame_ops a little past the budget; then the next call pauses at once, and gives up
        uint32_t frame_left = frame_ops < SUPERLUMI_MAX_OPS ? SUPERLUMI_MAX_OPS - frame_ops : 0;
        uint32_t allowed    = slice_left < frame_left ? slice_left : frame_left;
        budget              = allowed;
        int32_t value;
        if (paused) {
            value = run(RESUME);
        } else if (step == STEP_RENDER) {
            vars[SL_VAR_LED] = step_led;
            vars[SL_VAR_X]   = g_led_config.point[step_led].x;
            vars[SL_VAR_Y]   = g_led_config.point[step_led].y;
            value            = run(handlers[SL_HANDLER_RENDER]);
        } else {
            value = run(handlers[step == STEP_INIT ? SL_HANDLER_INIT : SL_HANDLER_UPDATE]);
        }
        uint32_t used = allowed - budget + overrun;
        overrun       = 0;
        ran += used;
        frame_ops += used;
        if (paused) {
            if (frame_ops >= SUPERLUMI_MAX_OPS) give_up();
            break;
        }
        if (step == STEP_RENDER) {
            colors[step_led][0] = (uint8_t)(value >> 16);
            colors[step_led][1] = (uint8_t)(value >> 8);
            colors[step_led][2] = (uint8_t)value;
            if (value & SL_COLOR_RAW) {
                raw_colors[step_led / 8] |= (uint8_t)(1 << (step_led % 8));
            } else {
                raw_colors[step_led / 8] &= (uint8_t)~(1 << (step_led % 8));
            }
        }
        next_step();
    }
#ifdef SUPERLUMI_HOST_TEST
    if (ran > peak_call_ops) peak_call_ops = ran;
#endif
}

bool sl_render(effect_params_t *params) {
    RGB_MATRIX_USE_LIMITS(led_min, led_max);

    if (image_len) {
        // A new frame starts with QMK's, once the last one is done; a frame that needs more than one slice is drawn
        // as far as it got, as QMK's own effects draw their frames part by part
        if (params->iter == 0) {
            if (params->init || pending_init) start_over();
            if (step == STEP_IDLE) begin_frame();
        }
        run_slice();
    }

    // Without a script (none saved, or the saved one is for another firmware): the colour setting, so the lights
    // don't just go dark
    rgb_t fallback = {0};
    if (!image_len) fallback = hsv_to_rgb_nocie((hsv_t){rgb_matrix_config.hsv.h, rgb_matrix_config.hsv.s, 255});
    for (uint8_t i = led_min; i < led_max; i++) {
        RGB_MATRIX_TEST_LED_FLAGS();
        if (image_len) {
            draw(i, colors[i][0], colors[i][1], colors[i][2], is_raw(i));
        } else {
            draw(i, fallback.r, fallback.g, fallback.b, false);
        }
    }
    return rgb_matrix_check_finished_leds(led_max);
}

void sl_task(void) {
    if (image_len) run_slice();
}

#ifdef SUPERLUMI_HOST_TEST
int32_t sl_debug_global(uint8_t index) {
    return index < nglobals ? globals[index] : 0;
}

// Runs one handler call to the end on a whole frame's budget, abandoning a frame in progress
static int32_t debug_run(uint8_t handler) {
    paused = false;
    step   = STEP_IDLE;
    sl_take_keys(); // the keys as they are now: a debug call is a frame of its own
    take_inputs();
    budget       = SUPERLUMI_MAX_OPS;
    int32_t want = run(handlers[handler]);
    overrun      = 0;
    if (paused) {
        paused        = false;
        runtime_error = SL_ERR_BUDGET;
        return -1;
    }
    return want;
}

int32_t sl_debug_call(uint8_t handler, int32_t led, int32_t x, int32_t y, int32_t dt) {
    if (!image_len || handler >= SL_HANDLER_COUNT) return -1;
    if (handler == SL_HANDLER_INIT) {
        // As when the effect starts over, which also works without an init handler
        start_over();
        need_init       = false;
        vars[SL_VAR_DT] = 0; // as on the keyboard: init runs as the effect starts
        if (handlers[handler] != SL_NO_HANDLER) debug_run(handler);
        return -1;
    }
    if (handlers[handler] == SL_NO_HANDLER) return -1;
    vars[SL_VAR_LED] = led;
    vars[SL_VAR_X]   = x;
    vars[SL_VAR_Y]   = y;
    vars[SL_VAR_DT]  = dt;
    return debug_run(handler);
}

void sl_debug_finish_frame(void) {
    while (image_len && step != STEP_IDLE) {
        run_slice();
    }
    for (uint8_t i = 0; i < RGB_MATRIX_LED_COUNT; i++) {
        if (image_len && HAS_ANY_FLAGS(g_led_config.flags[i], rgb_matrix_config.flags)) draw(i, colors[i][0], colors[i][1], colors[i][2], is_raw(i));
    }
}

void sl_debug_slice(uint32_t ops) {
    slice_ops = ops ? ops : 1; // a slice of 0 never gets anywhere
}

bool sl_debug_frame_done(void) {
    return step == STEP_IDLE;
}

uint32_t sl_debug_peak_ops(void) {
    uint32_t peak = peak_ops;
    peak_ops      = 0;
    return peak;
}

uint32_t sl_debug_peak_call_ops(void) {
    uint32_t peak = peak_call_ops;
    peak_call_ops = 0;
    return peak;
}

uint32_t sl_debug_checks(void) {
    return checks;
}

uint32_t sl_debug_passes(void) {
    return passes;
}
#endif
