// SPDX-License-Identifier: GPL-2.0-or-later
#include QMK_KEYBOARD_H
#include "pqp.h"
#include "pqp_generated.h"
// Board and keymap headers can set these independently of the Make flags.
#if defined(VIA_ENABLE) || defined(RAW_HID_BOOTLOADER_ENABLE) || defined(SUPERLUMI_INSECURE)
#    error "PQP cannot share raw HID with VIA, legacy bootloader requests or insecure SuperLumi"
#endif
#ifdef PQP_STATIC_LAYERS
#    if defined(SUPERLUMI_ENABLE) || defined(ENCODER_MAP_ENABLE) || defined(DYNAMIC_KEYMAP_ENABLE)
#        error "Static PQP maps require a fixed matrix without encoders or uploads"
#    endif
#    include "keymap_introspection.h"
#    define PQP_LAYER_COUNT PQP_STATIC_LAYERS
#else
#    include "dynamic_keymap.h"
#    include "nvm_eeprom_dynamic_keymap_internal.h"
#    define PQP_LAYER_COUNT DYNAMIC_KEYMAP_LAYER_COUNT
#endif
#include "raw_hid.h"
#include "host.h"
#include "version.h"
#include "eeprom.h"
#ifdef EEPROM_WEAR_LEVELING
#    include "eeprom_driver.h"
#    include "wear_leveling.h"
#    define storage_failed() eeprom_wear_leveling_failed()
#else
#    define storage_failed() false
#endif
#ifdef SUPERLUMI_ENABLE
#    include "superlumi.h"
#endif
#ifdef CONFIRMATION_ENABLE
#    include "confirmation/confirmation.h"
#    if defined(PQP_EEPROM_SHADOW) && !defined(CONFIRMATION_KEY)
#        error PQP_EEPROM_SHADOW requires a physical confirmation key
#    endif
#else
#    if defined(PQP_BOOTLOADER_ENABLE) || defined(PQP_DYNAMIC) || defined(PQP_ANALOG) || defined(PQP_POWER_ENABLE)
#        error This PQP profile needs physical confirmation
#    endif
#    define confirmation_waiting() false
#endif
#ifdef PQP_POWER_ENABLE
#    include "power.h"
#    ifdef BATTERY_ENABLE
#        include "battery.h"
#    endif
#endif
#if defined(PQP_POWER_ENABLE) || defined(WIRELESS_DRIVER_LINKER)
#    include "low_power.h"
#endif
#ifdef WIRELESS_DRIVER_LINKER
#    include "linker_smsg.h"
#endif

static uint16_t get16(const uint8_t *p) {
    return p[0] | (uint16_t)p[1] << 8;
}
static uint32_t get32(const uint8_t *p) {
    return get16(p) | (uint32_t)get16(p + 2) << 16;
}
static void put16(uint8_t *p, uint16_t n) {
    p[0] = n;
    p[1] = n >> 8;
}
static void put32(uint8_t *p, uint32_t n) {
    put16(p, n);
    put16(p + 2, n >> 16);
}

#ifdef PQP_DYNAMIC
#    include "dynamic.inc"
#endif
#ifdef PQP_POWER_ENABLE
static uint8_t host_change[3];

__attribute__((weak)) uint8_t pqp_battery_percent(void) {
#    ifdef BATTERY_ENABLE
    return battery_has_sample() ? battery_get_percent() : PQP_POWER_UNKNOWN;
#    else
    return PQP_POWER_UNKNOWN;
#    endif
}

__attribute__((weak)) uint8_t pqp_charge_state(void) {
    return PQP_POWER_UNKNOWN;
}

static bool pqp_host_allowed(uint8_t host, uint8_t profile, bool pair) {
    if (host < CONNECTION_HOST_USB || host > CONNECTION_HOST_2P4GHZ) return false;
    host_driver_t *driver = connection_get_host_driver(host);
    if (!driver) return false;
    if (host == CONNECTION_HOST_BLUETOOTH) {
        if (!driver->set_profile || !driver->get_profile || profile >= driver->profile_count) return false;
    } else if (profile || (pair && host == CONNECTION_HOST_USB)) {
        return false;
    }
    return pqp_host_allowed_kb(host, pair);
}

static void pqp_select_host(uint8_t host, uint8_t profile, bool pair) {
    if (!pqp_host_allowed(host, profile, pair)) return;
    if (host == CONNECTION_HOST_BLUETOOTH) connection_set_profile(host, profile);
    connection_set_host_noeeprom(host);
    // The connection setting changes immediately, the radio switches in
    // host_task(). Pairing before that can target the previous peer.
    host_task();
    if (host_get_active_driver() == connection_get_host_driver(host)) pqp_host_selected_kb(host, pair);
}
#endif
#ifdef PQP_ANALOG
#    include "analog.h"
static uint16_t analog[3];
#endif
#define MAP_BYTES (MATRIX_ROWS * MATRIX_COLS * PQP_LAYER_COUNT * 2)
#ifdef ENCODER_MAP_ENABLE
#    define ENC_BYTES (NUM_ENCODERS * PQP_LAYER_COUNT * 4)
#else
#    define ENC_BYTES 0
#endif
#define LAYOUT_OFFSET (MAP_BYTES + ENC_BYTES)
#define MAP_SIZE (LAYOUT_OFFSET + 1)
#ifndef PQP_STATIC_LAYERS
#    define NVM ((uint8_t *)(uintptr_t)EECONFIG_SIZE)
#    define DATA ((uint8_t *)(uintptr_t)DYNAMIC_KEYMAP_EEPROM_ADDR)
_Static_assert(DYNAMIC_KEYMAP_EEPROM_ADDR == EECONFIG_SIZE + 4 && DYNAMIC_KEYMAP_MACRO_EEPROM_ADDR == DYNAMIC_KEYMAP_EEPROM_ADDR + LAYOUT_OFFSET, "PQP needs a contiguous dynamic keymap");
#endif
#define BLOB(s, i) (((s) << 8) | (i))

__attribute__((weak)) void pqp_layout(uint8_t option) {}
__attribute__((weak)) void pqp_light_changed(uint8_t field, pqp_light_action_t action) {}

#ifdef PQP_STATIC_LAYERS
void pqp_init(void) {}
#else
// The three-byte marker is invalid throughout a write. The fourth byte is the
// layout option. Leave macro capacity and keyboard-owned storage untouched.
static const uint8_t signature[] = {0xD1, PQP_STORAGE_ID & 255, PQP_STORAGE_ID >> 8};

static inline bool invalidate_map(void) {
    // The cache can already contain zero after a failed flash write.
    if (storage_failed()) return false;
    eeprom_update_byte(NVM, 0);
    return !storage_failed() && eeprom_read_byte(NVM) == 0;
}

// At boot an incompatible marker is already invalid. Populate the live
// defaults even if storage is unavailable, but never publish a failed reset.
static void reset_invalid_map(bool macros) {
    dynamic_keymap_reset();
    if (macros) dynamic_keymap_macro_reset();
    eeprom_update_byte(NVM + 3, 0);
    if (!storage_failed()) eeprom_update_block(signature, NVM, 3);
    pqp_layout(0);
}
void pqp_init(void) {
    uint8_t marker[3];
    eeprom_read_block(marker, NVM, 3);
    if (memcmp(marker, signature, 3)) {
        eeprom_update_byte(NVM, 0);
        reset_invalid_map(true);
    } else
        pqp_layout(eeprom_read_byte(NVM + 3));
}
#endif

static uint16_t total, subscriptions;
#ifdef CONFIRMATION_ENABLE
static uint16_t operation, target, written;
#    define TRANSFER_TIMEOUT_MS 10000u
static uint32_t last_write;
#    ifdef LOW_POWER_ENABLE
static bool verifying;
#    endif
#endif
static uint32_t subscribed, watch_since, handoff_at;
static bool     handoff;
enum { WATCH_OFF, WATCH_STARTING, WATCH_VISIBLE };
static uint8_t  watching;
static uint8_t  event_counter;
#ifdef PROTOCOL_CHIBIOS
// A USB subscription can use a wider report than the Linker transport.
#    define EVENT_CAPACITY 64
static uint8_t event_size;
#else
#    define EVENT_CAPACITY 32
#    define event_size EVENT_CAPACITY
#endif
#if defined(DYNAMIC_TAPPING_TERM_ENABLE) && defined(CONFIRMATION_ENABLE)
static uint16_t argument;
#endif
static host_driver_t *owner;

#ifdef CONFIRMATION_ENABLE
void pqp_cancel_visible(void) {
    // A confirmed restart or host change no longer needs the indicator.
    watching = WATCH_OFF;
    pqp_abort_upload();
}

static bool deferred_operation(void) {
    return operation == CMD_RESTART || operation == CMD_RESTART_BOOTLOADER || operation == CMD_SELECT_HOST;
}
#endif

bool pqp_transaction_active(void) {
#if defined(LOW_POWER_ENABLE) && defined(CONFIRMATION_ENABLE)
    // Keep an accepted upload awake across the mandatory cooldown and
    // one bounded readback window. Polling cannot extend that deadline.
    if (verifying && timer_elapsed32(last_write) > CONFIRMATION_COOLDOWN + TRANSFER_TIMEOUT_MS) verifying = false;
    if (verifying) return true;
#endif
    return total || confirmation_waiting();
}

bool pqp_cancel(void) {
    bool deferred = false;
#ifdef CONFIRMATION_ENABLE
    deferred = deferred_operation() || operation == CMD_WATCH;
    pqp_cancel_visible();
    handoff   = false;
    operation = 0;
#endif
    subscriptions = 0;
    owner         = NULL;
    return deferred;
}

static uint8_t watch_state(void) {
    // Bound a stalled display separately from the ten seconds of visible observation.
    if (watching == WATCH_OFF) return WATCH_OFF;
    uint16_t limit = watching == WATCH_STARTING ? 2000 : 10000;
    if (timer_elapsed32(watch_since) >= limit || owner != host_get_active_driver()) watching = WATCH_OFF;
    return watching;
}

bool pqp_watching(void) {
    return watch_state() != WATCH_OFF;
}

#ifdef PQP_EXTENDED_DIAGNOSTICS
#    include "diagnostics.inc"
#endif
#ifdef CONFIRMATION_ENABLE
void pqp_watch_flushed(void) {
    if (watch_state() != WATCH_STARTING) return;
#    ifdef PQP_EXTENDED_DIAGNOSTICS
    begin_observation();
#    endif
    watching    = WATCH_VISIBLE;
    watch_since = timer_read32();
}
#endif

static uint16_t blob_size(uint16_t id) {
    switch (id) {
        case BLOB(0, 0):
            return sizeof(description);
        case BLOB(0, 1):
            return total;
#ifdef PQP_DYNAMIC
        case BLOB(8, 0):
            return RULES_SIZE;
#endif
#ifdef PQP_STATIC_LAYERS
        case BLOB(2, 2):
#endif
        case BLOB(2, 0):
            return MAP_SIZE;
#ifndef PQP_STATIC_LAYERS
        case BLOB(2, 1):
            return dynamic_keymap_macro_get_buffer_size();
        case BLOB(2, 2):
            return MAP_SIZE + dynamic_keymap_macro_get_buffer_size();
#endif
#ifdef SUPERLUMI_ENABLE
        case BLOB(4, 0): {
            uint16_t size;
            sl_image(&size);
            return size;
        }
#endif
        default:
            return 0;
    }
}

#ifndef PQP_STATIC_LAYERS
// One canonical stream for ranges, complete maps and backups. Keycodes in
// dynamic_keymap EEPROM are big endian, PQP words are little endian.
static uint8_t *address(uint16_t id, uint16_t pos) {
    if (id == BLOB(2, 1)) pos += MAP_SIZE;
    if (pos == LAYOUT_OFFSET) return NVM + 3;
    return DATA + (pos < LAYOUT_OFFSET ? (pos ^ 1) : pos - 1);
}
#endif

#ifdef CONFIRMATION_ENABLE
#    include "upload.inc"
#endif

static void read_blob(uint16_t id, uint16_t offset, uint8_t *p, uint8_t n) {
#ifdef PQP_DYNAMIC
    if (id == BLOB(8, 0)) {
        memcpy(p, rules + offset, n);
        return;
    }
#endif
    if (!id) {
        memcpy(p, description + offset, n);
        return;
    }
#ifdef CONFIRMATION_ENABLE
    if (id == 1) {
        memcpy(p, staged + offset, n);
        return;
    }
#endif
#ifdef SUPERLUMI_ENABLE
    if (id == BLOB(4, 0)) {
        uint16_t size;
        memcpy(p, sl_image(&size) + offset, n);
        return;
    }
#endif
#ifdef PQP_STATIC_LAYERS
    // Keymap and backup both end with the fixed layout option. The two
    // volatile recorder slots are unrelated to PQP text macros.
    for (uint8_t i = 0; i < n; ++i, ++offset) {
        uint16_t index = offset / 2;
        uint16_t key   = offset == LAYOUT_OFFSET ? 0 : keycode_at_keymap_location(index / (MATRIX_ROWS * MATRIX_COLS),
                                                                                 (index / MATRIX_COLS) % MATRIX_ROWS, index % MATRIX_COLS);
        p[i]           = offset & 1 ? key >> 8 : key;
    }
#else
    for (uint8_t i = 0; i < n; i++)
        p[i] = eeprom_read_byte(address(id, offset + i));
#endif
}

#ifdef CONFIRMATION_ENABLE
// Called exactly once by the physical chord detector. Keep PQP results
// separate from SuperLumi's own pending/cancelled codes.
uint8_t confirmation_apply(void) {
    uint8_t result = PQP_OK;
    switch (operation) {
        case CMD_BLOB_COMMIT:
            return upload_commit();
#    ifdef SUPERLUMI_ENABLE
        case CMD_SCRIPT_SAVE:
        case CMD_SCRIPT_ERASE: {
            // Both operations also use the saved RGB record. A prior write
            // failure makes that cache unreliable even if script flash works.
            if (storage_failed()) return PQP_NO_STORAGE;
            uint8_t status = pqp_store(operation == CMD_SCRIPT_ERASE);
            if (storage_failed() || status == SUPERLUMI_STATUS_NO_STORAGE) return PQP_NO_STORAGE;
            if (status) result = PQP_FAILED;
            break;
        }
#    endif
        case CMD_RESET_MAP:
        case CMD_RESET:
            // A full reset also rewrites the dynamic keymap.
            if (!invalidate_map()) return PQP_NO_STORAGE;
            if (operation == CMD_RESET && !eeconfig_reset()) return PQP_NO_STORAGE;
            reset_invalid_map(operation == CMD_RESET);
            return storage_failed() ? PQP_NO_STORAGE : PQP_OK;
#    ifdef PQP_POWER_ENABLE
        case CMD_SELECT_HOST:
            if (!pqp_host_allowed(host_change[0], host_change[1], host_change[2])) return PQP_LOCKED;
            handoff_at = timer_read32();
            break;
#    endif
#    ifdef PQP_ANALOG
        case CMD_ANALOG_CONFIG:
            if (!pqp_thresholds(analog[0], analog[1], analog[2])) result = PQP_FAILED;
            break;
        case CMD_CALIBRATE:
            if (!pqp_calibrate()) result = PQP_FAILED;
            break;
#    endif
        case CMD_WATCH:
            watching    = WATCH_STARTING;
            watch_since = timer_read32();
            break;
        case CMD_RESTART:
        case CMD_RESTART_BOOTLOADER:
            handoff_at = timer_read32();
            break; // deferred until the status reply
#    ifdef DYNAMIC_TAPPING_TERM_ENABLE
        case CMD_SET:
            g_tapping_term = argument;
            break;
#    endif
        default:
            result = PQP_UNSUPPORTED;
    }
    return result;
}
static uint8_t arm(uint16_t command, uint32_t token) {
    if (!token) return PQP_BAD_REQUEST;
    if (total && command != CMD_BLOB_COMMIT) return PQP_BUSY;
    if (pqp_watching() || confirmation_waiting() || handoff) return PQP_BUSY;
    if (confirmation_mode() == CONFIRMATION_LOCKED || !rgb_matrix_is_enabled()) return PQP_LOCKED;
    if (confirmation_cooling_down()) return PQP_BUSY;
#    ifdef LOW_POWER_ENABLE
    verifying = false;
#    endif
    confirmation_start(token);
    operation = command;
    owner     = host_get_active_driver();
    return PQP_PENDING;
}
#endif

#include "settings.inc"

// pqp_receive checks fixed lengths and variable-length prefixes against
// the generated request table before passing the payload to a handler.
static uint8_t dispatch(uint16_t cmd, uint8_t *p, uint8_t n, uint8_t *len, uint8_t size) {
    uint8_t  room = size - 8;
    uint16_t id   = n >= 2 ? BLOB(p[0], p[1]) : 0;
    switch (cmd) {
        case CMD_HELLO:
            p[0] = 1;
            p[1] = 0;
            put16(p + 2, size);
            p[4] = 1;
            p[5] = room;
            put32(p + 6, PQP_UPLOAD_CAPACITY);
            memcpy(p + 10, digest, 12);
            *len = 22;
            break;
        case CMD_SUBSYSTEMS: {
            uint16_t cursor = get16(p), count = sizeof(directory) / 5;
            if (cursor >= count) return PQP_BAD_REQUEST;
            uint8_t amount = MIN(count - cursor, (room - 4) / 5);
            put16(p, cursor + amount == count ? 0xffff : cursor + amount);
            p[2] = amount;
            p[3] = 5;
            memcpy(p + 4, directory + 5 * cursor, 5 * amount);
            *len = 4 + 5 * amount;
            break;
        }
        case CMD_ECHO:
            *len = n;
            break;
        case CMD_BLOB_INFO:
#ifdef SUPERLUMI_ENABLE
            if (!blob_size(id) && id != 1 && id != BLOB(4, 0)) return PQP_UNSUPPORTED;
#elif defined(CONFIRMATION_ENABLE)
            if (!blob_size(id) && id != 1) return PQP_UNSUPPORTED;
#else
            if (!blob_size(id)) return PQP_UNSUPPORTED;
#endif
            put32(p, blob_size(id));
            put32(p + 4, id ? blob_size(id) : PQP_DECODED);
            p[8] = !id;
            p[9] = 1;
#ifdef CONFIRMATION_ENABLE
            if (writable(id)) p[9] |= 2;
#endif
            *len = 10;
            break;
        case CMD_BLOB_READ: {
            uint32_t offset = get32(p + 2);
            uint8_t  count  = p[6];
            if (!count || count > room || offset > blob_size(id) || offset + count > blob_size(id)) return PQP_BAD_REQUEST;
            read_blob(id, offset, p, count);
            *len = count;
            break;
        }
        case CMD_DEVICE: {
            put32(p, timer_read32());
            uint8_t count = MIN(sizeof(QMK_VERSION) - 1, room - 4);
            memcpy(p + 4, QMK_VERSION, count);
            *len = count + 4;
            break;
        }
        case CMD_GET:
        case CMD_SET:
        case CMD_SAVE:
        case CMD_REVERT:
            return setting(cmd, p, n, len);
        case CMD_SUBSCRIBE:
            if (size > EVENT_CAPACITY) return PQP_UNSUPPORTED;
#ifdef PROTOCOL_CHIBIOS
            event_size = size;
#endif
            subscriptions = get16(p);
            subscribed    = timer_read32();
            owner         = host_get_active_driver();
            break;
        case CMD_DIAGNOSTICS:
            put32(p, get_matrix_scan_rate());
            put16(p + 4, layer_state);
            *len = 6;
            break;
#ifdef PQP_POWER_ENABLE
        case CMD_SELECT_HOST: {
            if (p[2] > 1) return PQP_BAD_REQUEST;
            if (!pqp_host_allowed(p[0], p[1], p[2])) return PQP_LOCKED;
            uint8_t status = arm(cmd, get32(p + 3));
            if (status == PQP_PENDING) memcpy(host_change, p, 3);
            return status;
        }
        case CMD_POWER:
            p[0] = connection_get_host();
            p[1] = connection_get_profile(CONNECTION_HOST_BLUETOOTH);
            p[2] = pqp_battery_percent();
            p[3] = low_power_get_level();
            p[4] = pqp_charge_state();
            p[5] = low_power_last_wake_reason();
            *len = 6;
            break;
#endif
#ifdef CONFIRMATION_ENABLE
#    ifdef PQP_ANALOG
        case CMD_ANALOG_INFO:
            put16(p, MATRIX_ROWS * MATRIX_COLS);
            put16(p + 2, pqp_travel());
            *len = 4;
            break;
        case CMD_ANALOG_READ: {
            if (watch_state() != WATCH_VISIBLE) return PQP_LOCKED;
            if (get16(p) >= MATRIX_ROWS * MATRIX_COLS) return PQP_BAD_REQUEST;
            put16(p, pqp_sample(get16(p)));
            *len = 2;
            break;
        }
        case CMD_ANALOG_CONFIG: {
            if (get16(p) >= MATRIX_ROWS * MATRIX_COLS || get16(p + 2) > pqp_travel() || get16(p + 4) > pqp_travel()) return PQP_BAD_REQUEST;
            uint8_t status = arm(cmd, get32(p + 6));
            if (status == PQP_PENDING) memcpy(analog, p, 6);
            return status;
        }
        case CMD_CALIBRATE:
            return arm(cmd, get32(p));
#    endif
#    ifdef SUPERLUMI_ENABLE
        case CMD_HOST_VALUES:
            sl_host_values(p);
            break;
        case CMD_LED_READ: {
            if (watch_state() != WATCH_VISIBLE) return PQP_LOCKED;
            if (!p[1] || p[1] * 3 > room || p[0] + p[1] > RGB_MATRIX_LED_COUNT) return PQP_BAD_REQUEST;
            *len = p[1] * 3;
            sl_read_leds(p[0], p[1], p);
            break;
        }
        case CMD_SCRIPT_INFO:
            put16(p, SUPERLUMI_MAX_IMAGE);
            put16(p + 2, SUPERLUMI_ARENA_SIZE);
            p[4]  = RGB_MATRIX_LED_COUNT;
            p[5]  = MATRIX_ROWS;
            p[6]  = MATRIX_COLS;
            p[7]  = sl_is_loaded();
            p[8]  = sl_runtime_error();
            p[9]  = superlumi_storage_available();
            p[10] = rgb_matrix_get_mode() == RGB_MATRIX_SCRIPT;
            p[11] = SL_VERSION;
            p[12] = confirmation_mode();
            *len  = 13;
            break;
#    endif
        case CMD_BLOB_BEGIN:
            return upload_begin(id, get16(p + 2));
        case CMD_BLOB_WRITE:
            return upload_write(p, n);
        case CMD_BLOB_COMMIT:
            if (confirmation_waiting()) return PQP_BUSY;
            if (!total || total != written || get16(p) != checksum(staged, total)) return PQP_BAD_REQUEST;
            if (target >= BLOB(2, 0) && target <= BLOB(2, 2)) {
                if (target != BLOB(2, 0) && staged[total - 1]) return PQP_BAD_REQUEST;
                if (target != BLOB(2, 1) && staged[LAYOUT_OFFSET] > PQP_LAYOUT_MAX) return PQP_BAD_REQUEST;
            }
#    ifdef SUPERLUMI_ENABLE
            else if (target == BLOB(4, 0) && sl_check(staged, total)) return PQP_BAD_REQUEST;
#    endif
#    ifdef PQP_DYNAMIC
            else if (target == BLOB(8, 0) && !rules_valid(staged)) return PQP_BAD_REQUEST;
#    endif
            return arm(cmd, get32(p + 2));
        case CMD_RESTART:
#    ifdef PQP_BOOTLOADER_ENABLE
        case CMD_RESTART_BOOTLOADER:
#    endif
        case CMD_RESET:
        case CMD_RESET_MAP:
#    ifdef SUPERLUMI_ENABLE
        case CMD_SCRIPT_SAVE:
        case CMD_SCRIPT_ERASE:
#    endif
        case CMD_WATCH:
            return arm(cmd, get32(p));
        case CMD_CONFIRM_STATUS: {
            if (!get32(p)) return PQP_BAD_REQUEST;
            uint8_t status = confirmation_status(get32(p));
            // The chord authorizes WATCH. Only a displayed steady frame starts it.
            bool confirmed_watch = status == PQP_OK && operation == CMD_WATCH;
            if (confirmed_watch && !pqp_watching()) return PQP_CANCELLED;
            if (status == CONFIRMATION_PENDING || (confirmed_watch && watching == WATCH_STARTING)) {
                p[0] = !confirmed_watch && confirmation_ready();
                *len = 1;
                return PQP_PENDING;
            }
            if (status == CONFIRMATION_CANCELLED || status == CONFIRMATION_UNKNOWN) return PQP_CANCELLED;
            if (!status && deferred_operation() && !handoff) {
                if (!owner || owner != host_get_active_driver() || timer_elapsed32(handoff_at) > 2000) return PQP_CANCELLED;
                handoff    = true;
                handoff_at = timer_read32();
            }
            return status;
        }
#    ifdef PQP_EXTENDED_DIAGNOSTICS
        case CMD_BOUNCE:
            if (watch_state() != WATCH_VISIBLE) return PQP_LOCKED;
            if (p[0] >= MATRIX_ROWS || MATRIX_COLS > room) return PQP_BAD_REQUEST;
            memcpy(p, bounce[p[0]], MATRIX_COLS);
            *len = MATRIX_COLS;
            break;
#    endif
        case CMD_MATRIX:
            if (watch_state() != WATCH_VISIBLE) return PQP_LOCKED;
            if (MATRIX_ROWS * sizeof(matrix_row_t) > room) return PQP_UNSUPPORTED;
            for (uint8_t row = 0; row < MATRIX_ROWS; row++) {
                matrix_row_t keys = matrix_get_row(row) & ~confirmation_hidden_keys()[row];
                memcpy(p + row * sizeof(keys), &keys, sizeof(keys));
            }
            *len = MATRIX_ROWS * sizeof(matrix_row_t);
            break;
        case CMD_STOP:
            watching = WATCH_OFF;
            break;
#endif
        default:
            return PQP_UNSUPPORTED;
    }
    return PQP_OK;
}

void pqp_receive(uint8_t *frame, uint8_t size) {
    if (size < 32 || frame[0] != 0xf1 || frame[1] != 0) return;
#ifdef CONFIRMATION_ENABLE
    if (owner && owner != host_get_active_driver()) confirmation_cancel_upload();
#endif
    uint8_t  len    = 0;
    uint16_t cmd    = BLOB(frame[4], frame[5]);
    uint8_t  status = PQP_UNSUPPORTED;
    for (unsigned i = 0; i < sizeof(requests) / sizeof(requests[0]); ++i) {
        if (requests[i].command != cmd) continue;
        uint8_t expected = requests[i].length;
        status           = frame[6] || frame[7] > size - 8 || frame[7] < (expected & 127) || (!(expected & 128) && frame[7] != expected) ? PQP_BAD_REQUEST : dispatch(cmd, frame + 8, frame[7], &len, size);
        break;
    }
#ifdef CONFIRMATION_ENABLE
    // Only the initial PENDING reply carries timing overrides. Leave
    // the default empty reply and the one-byte readiness poll unchanged.
    if (status == PQP_PENDING && cmd != CMD_CONFIRM_STATUS && (CONFIRMATION_TIMEOUT != 30000 || CONFIRMATION_COOLDOWN != 2000)) {
        put32(frame + 8, CONFIRMATION_TIMEOUT);
        put32(frame + 12, CONFIRMATION_COOLDOWN);
        len = 8;
    }
#endif
    frame[6] = status;
    frame[1] = 1;
    frame[7] = len;
    memset(frame + 8 + len, 0, size - 8 - len);
    raw_hid_send(frame, size);
}

static void send_event(uint8_t group, uint8_t sub, uint8_t id, const void *data, uint8_t length) {
    if (!(subscriptions & group)) return;
    uint8_t frame[EVENT_CAPACITY] = {0xf1, 2, 0, 0, sub, id, 0, length + 1, ++event_counter};
    if (owner == host_get_driver()) {
#if defined(PROTOCOL_CHIBIOS) || defined(QMK_MCU_SH68F90)
        extern bool pqp_usb_idle(void);
        if (!pqp_usb_idle()) return;
#else
        return;
#endif
    }
#ifdef WIRELESS_DRIVER_LINKER
    else if (smsg_is_busy() || low_power_get_level() != LOW_POWER_ACTIVE)
        return;
#endif
    memcpy(frame + 9, data, length);
    raw_hid_send(frame, event_size);
}

static void event(uint8_t group, uint8_t sub, uint32_t value, uint8_t length) {
    send_event(group, sub, 1, &value, length);
}
#ifdef PQP_EXTENDED_DIAGNOSTICS
void pqp_log(const char *text) {
    if (watch_state() == WATCH_VISIBLE && timer_elapsed32(subscribed) < 10000) send_event(8, 6, 2, text, MIN(strlen(text), 23));
}
#endif

void pqp_task(void) {
#ifdef CONFIRMATION_ENABLE
    if ((pqp_transaction_active() || watching || handoff) && host_get_active_driver() != owner) {
        confirmation_cancel_upload();
        handoff = false;
    }
#endif
    if (handoff && timer_elapsed32(handoff_at) >= RAW_HID_BOOTLOADER_DELAY) {
#ifdef PQP_POWER_ENABLE
        if (operation == CMD_SELECT_HOST) {
            operation = 0;
            handoff   = false;
            pqp_select_host(host_change[0], host_change[1], host_change[2]);
            return;
        }
#endif
#if defined(PQP_BOOTLOADER_ENABLE) && defined(CONFIRMATION_ENABLE)
        if (operation == CMD_RESTART_BOOTLOADER) reset_keyboard();
#endif
        soft_reset_keyboard();
    }
#ifdef CONFIRMATION_ENABLE
    if (total && !confirmation_waiting() && timer_elapsed32(last_write) > TRANSFER_TIMEOUT_MS) pqp_abort_upload();
#endif
#ifdef PQP_EXTENDED_DIAGNOSTICS
    static uint32_t last_log;
    if ((subscriptions & 8) && watch_state() == WATCH_VISIBLE && timer_elapsed32(last_log) >= 1000) {
        last_log = timer_read32();
        pqp_log("matrix observation");
    }
#endif
    if (!subscriptions) return;
    if (timer_elapsed32(subscribed) >= 10000 || host_get_active_driver() != owner) {
        subscriptions = 0;
        return;
    }
    static layer_state_t layer;
    if (layer != layer_state) {
        layer = layer_state;
        event(1, 6, layer, 4);
    }
#ifdef SUPERLUMI_ENABLE
    static uint8_t error;
    if (error != sl_runtime_error()) {
        error = sl_runtime_error();
        event(2, 4, error, 1);
    }
#endif
#ifdef PQP_POWER_ENABLE
    static uint8_t battery;
    if (subscriptions & 4) {
        uint8_t percent = pqp_battery_percent();
        if (battery != percent) {
            battery = percent;
            event(4, 5, battery, 1);
        }
    }
#endif
}
