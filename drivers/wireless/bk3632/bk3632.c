// SPDX-License-Identifier: GPL-2.0-or-later
// RK87-compatible radio firmware protocol. The chip alone does not determine it.
#include "bk3632.h"
#ifdef BK3632_GENERATED_NAMES
#    include "bk3632_names.h"
#endif
#include "connection.h"
#ifdef BK3632_NAME_EECONFIG
#    include "eeconfig.h"
#endif
#include "timer.h"
#include <string.h>
#ifdef LOW_POWER_ENABLE
#    include "low_power.h"
#endif

enum {
    CMD_LINK     = 1,
    CMD_KEYBOARD = 2,
    CMD_EXTRA    = 5,
    CMD_IDLE     = 6,
    CMD_NAME     = 8,
    CMD_STATUS   = 10,
    CMD_WAKE     = 12,
    DONGLE       = 0,
    BT_FIRST     = 1,
    BT_PROFILES  = 3,
    INACTIVE     = 255,
    POLL_MS      = 100,
    RETRY_MS     = 250,
    WAKE_POLL_MS = 20,
    WAKE_WAIT_MS = 2000,
#ifdef LOW_POWER_ENABLE
    QUEUE_SIZE = 32, // Two all-up reports and up to 15 taps during resume.
#else
    QUEUE_SIZE = 8,
#endif
};

// Queue indices wrap with a mask. SDCC only warns on a failed _Static_assert.
typedef char bk3632_queue_must_be_power_of_two[(QUEUE_SIZE && !(QUEUE_SIZE & (QUEUE_SIZE - 1))) ? 1 : -1];

// Do all transfers in housekeeping. In particular, never put a 32-byte packet
// or a bus timeout on the action processing stack.
static uint8_t packet[32];
static uint8_t desired = INACTIVE;
static uint8_t leds;
// Only send the pairing command once. Keep its indication until the
// next positive connection status or an explicit link change.
enum { PAIR_NONE, PAIR_REQUESTED, PAIR_SENT };
static uint8_t pair;
static enum { OFF, RELEASE_KEYS, RELEASE_EXTRA, WAKE, SELECT_LINK, WAIT_LINK, ONLINE, SET_NAME } state;
static uint16_t last_poll;
static uint16_t retry_at;
static bool     backing_off;
static uint8_t  missed_status;
static bool     resync;
static uint8_t  battery = UINT8_MAX;

#if defined(BK3632_BT_ACK_MS) && !defined(BK3632_DONGLE_ONLY)
#    define BK3632_ASYNC_BT
#    if BK3632_BT_ACK_MS <= 0 || BK3632_BT_ACK_MS >= 32768
#        error "BK3632_BT_ACK_MS must fit a positive 16-bit timer interval"
#    endif
enum { BT_RETRIES = 3, STATUS_RECHECK_MS = 4, STATUS_GRACE_MS = 25 };
static bool    awaiting_ack, rechecking;
static uint8_t retries;
#else
#    define awaiting_ack false
#endif

#ifdef LOW_POWER_ENABLE
static bool     standby, sleeping, resume_dongle, waking;
static uint16_t wake_started;
#else
#    define waking false
#endif

bool bk3632_is_connected(void) {
    return state == ONLINE;
}

static connection_link_state_t link_state(void) {
    if (state == ONLINE) return CONNECTION_LINK_CONNECTED;
    if (desired == INACTIVE) return CONNECTION_LINK_UNKNOWN;
    return pair ? CONNECTION_LINK_PAIRING : CONNECTION_LINK_SEARCHING;
}

bool bk3632_battery_percent(uint8_t *percent) {
    if (battery > 100) return false;
    *percent = battery;
    return true;
}

typedef struct {
    uint8_t command;
    uint8_t data[6];
} pending_report_t;
static pending_report_t queue[QUEUE_SIZE];
static uint8_t          head, count;
#ifdef EXTRAKEY_ENABLE
static uint16_t consumer, system_usage;
#endif

static void begin_packet(uint8_t command, uint8_t size) {
    memset(packet, 0, size);
    packet[0] = 0xaa;
    packet[1] = size - 3;
    packet[2] = command;
}

static uint8_t finish_packet(void) {
    uint8_t end   = packet[1] + 2;
    uint8_t check = 0x55;
    for (uint8_t i = 0; i < end; i++)
        check -= packet[i];
    packet[end] = check;
    return end + 1;
}

static bool transmit(void) {
    return bk3632_transport_write(packet, finish_packet());
}

#if !defined(BK3632_DONGLE_ONLY) && (defined(BK3632_NAME_BLE) || defined(BK3632_NAME_CLASSIC))
#    define BK3632_HAS_NAMES
// Sink87G 2101 sends BLE then Classic, with a settling delay before
// and after each write. Use the existing nonblocking retry timer.
static const struct {
    uint8_t     selector;
    uint8_t     length;
    const char *text;
} names[] = {
#    ifdef BK3632_NAME_BLE
    {0, sizeof(BK3632_NAME_BLE) - 1, BK3632_NAME_BLE},
#    endif
#    ifdef BK3632_NAME_CLASSIC
    {1, sizeof(BK3632_NAME_CLASSIC) - 1, BK3632_NAME_CLASSIC},
#    endif
};
// SDCC only warns on a failed _Static_assert. An invalid array bound
// stops the build before a bad length can reach memcpy.
#    define NAME_FITS(name) (sizeof(name) > 1 && sizeof(name) - 1 <= sizeof(packet) - 6)
#    ifdef BK3632_NAME_BLE
typedef char bk3632_ble_name_must_be_1_to_26_bytes[NAME_FITS(BK3632_NAME_BLE) ? 1 : -1];
#    endif
#    ifdef BK3632_NAME_CLASSIC
typedef char bk3632_classic_name_must_be_1_to_26_bytes[NAME_FITS(BK3632_NAME_CLASSIC) ? 1 : -1];
#    endif
#    undef NAME_FITS
enum { NAME_DELAY_MS = 150, NAME_COUNT = sizeof(names) / sizeof(names[0]) };
// The radio may advertise as soon as a slot is selected. Program each
// name once per boot, resuming at the unsent name after a host switch.
static uint8_t name_index;
#    ifdef BK3632_NAME_EECONFIG
// The radio has no known name query. Remember the last fully acknowledged
// configuration in the keyboard word or a reserved part of its datablock.
static bool names_acked;

#        ifdef BK3632_NAME_EECONFIG_OFFSET
_Static_assert(BK3632_NAME_EECONFIG_OFFSET + sizeof(uint32_t) <= EECONFIG_KB_DATA_SIZE, "No room for radio name fingerprint");
static uint32_t read_name_fingerprint(void) {
    uint32_t value = 0;
    eeconfig_read_kb_datablock(&value, BK3632_NAME_EECONFIG_OFFSET, sizeof(value));
    return value;
}

static void save_name_fingerprint(uint32_t value) {
    eeconfig_update_kb_datablock(&value, BK3632_NAME_EECONFIG_OFFSET, sizeof(value));
}
#        else
#            define read_name_fingerprint eeconfig_read_kb
#            define save_name_fingerprint eeconfig_update_kb
#        endif

static uint32_t name_fingerprint(void) {
#        ifdef BK3632_NAME_FINGERPRINT
    return BK3632_NAME_FINGERPRINT;
#        else
    uint32_t hash = 2166136261UL; // FNV-1a, including selector and byte length
    for (uint8_t i = 0; i < NAME_COUNT; ++i) {
        hash = (hash ^ names[i].selector) * 16777619UL;
        hash = (hash ^ names[i].length) * 16777619UL;
        for (uint8_t j = 0; j < names[i].length; ++j)
            hash = (hash ^ (uint8_t)names[i].text[j]) * 16777619UL;
    }
    return hash ? hash : 1; // Zero means no saved configuration.
#        endif
}
#    endif

static void init_names(void) {
    name_index = 0;
#    ifdef BK3632_NAME_EECONFIG
    names_acked = true;
    if (read_name_fingerprint() == name_fingerprint()) name_index = NAME_COUNT;
#    endif
}

#    ifdef BK3632_HOST_TEST
void bk3632_test_reset_names(void) {
    init_names();
}
#    endif

static void wait_for_name(void) {
    retry_at    = timer_read() + NAME_DELAY_MS;
    backing_off = true;
}
#endif

static void discard_pending(void) {
#ifdef BK3632_ASYNC_BT
    awaiting_ack = false;
    rechecking   = false;
    retries      = 0;
#endif
    count = 0;
#ifdef EXTRAKEY_ENABLE
    consumer = system_usage = 0;
#endif
#ifdef LOW_POWER_ENABLE
    waking = false;
#endif
}

static void switch_link(uint8_t link, bool pairing) {
#ifdef BK3632_HAS_NAMES
    // A profile change during setup only changes the pending link.
    // Keep the settling time even after the last name packet.
    if ((state == SET_NAME || (state == SELECT_LINK && backing_off)) && link != INACTIVE && link != DONGLE) {
        desired = link;
        pair    = pairing ? PAIR_REQUESTED : PAIR_NONE;
        return;
    }
#endif
    // Drop unsent keystrokes on a handover. Send explicit all-up reports
    // to the old peer before changing its profile or leaving the radio.
    if (state == ONLINE)
        state = RELEASE_KEYS;
    else if (state != RELEASE_KEYS && state != RELEASE_EXTRA)
        state = WAKE;
#ifdef LOW_POWER_ENABLE
    standby = sleeping = false;
#endif
    battery       = UINT8_MAX;
    desired       = link;
    pair          = pairing ? PAIR_REQUESTED : PAIR_NONE;
    backing_off   = false;
    missed_status = 0;
    resync        = false;
    leds          = 0;
    discard_pending();
}

static void connect_dongle(void) {
    switch_link(DONGLE, false);
}

static void disconnect(void) {
    switch_link(INACTIVE, false);
}

#ifndef BK3632_DONGLE_ONLY
static uint8_t profile;

static void connect_bt(void) {
    switch_link(BT_FIRST + profile, false);
}

static uint8_t get_profile(void) {
    return profile;
}

static void set_profile(uint8_t next) {
    if (next >= BT_PROFILES || profile == next) return;
    profile = next;
    if (desired != INACTIVE && desired != DONGLE) connect_bt();
}
#endif

void bk3632_pair(void) {
    if (desired != INACTIVE) switch_link(desired, true);
}

#ifdef LOW_POWER_ENABLE
static void queue_releases(void);

// Drain pending releases before Stop and reselect the peer on wake without pairing.
static void set_power(uint8_t level) {
    if (desired == INACTIVE) return;
    sleeping = level == LOW_POWER_SLEEP;
    if (level >= LOW_POWER_STOP) {
        standby = true;
    } else if (standby) {
        standby = false;
        if (state == OFF) {
            switch_link(desired, false);
            if (resume_dongle) {
                waking       = true;
                wake_started = timer_read();
                queue_releases();
            } else {
                resync = true;
            }
        }
    }
}
#endif

static bool busy(void) {
#ifdef LOW_POWER_ENABLE
    if (standby) return state != OFF;
#endif
    return count || (state != OFF && state != ONLINE && state != WAIT_LINK);
}

static uint8_t keyboard_leds(void) {
    return leds;
}

static bool can_send_nkro(void) {
    return false;
}

// During standby recovery, keep the initial all-up reports at the front.
// Under sustained backpressure coalesce the newest report of the same type.
static pending_report_t *reserve(uint8_t command) {
    uint8_t index = (head + count) & (QUEUE_SIZE - 1);
    if (count < QUEUE_SIZE) {
        count++;
    } else {
        // A late ACK must retire the original head, never a new release.
        uint8_t protected_count = waking ? 2 : awaiting_ack ? 1 : 0;
        for (uint8_t i = 0; i < QUEUE_SIZE - protected_count; ++i) {
            index = (index - 1u) & (QUEUE_SIZE - 1);
            if (queue[index].command == command) return &queue[index];
        }
        index = (head + count - 2) & (QUEUE_SIZE - 1); // Keep the other type's final state.
    }
    queue[index].command = command;
    return &queue[index];
}

static void queue_releases(void) {
    memset(reserve(CMD_KEYBOARD)->data, 0, 6);
#ifdef EXTRAKEY_ENABLE
    memset(reserve(CMD_EXTRA)->data, 0, 4);
#endif
}

static void send_keyboard(report_keyboard_t *report) {
    if (state != ONLINE && !waking) return;
    pending_report_t *entry = reserve(CMD_KEYBOARD);
    entry->data[0]          = report->mods;
    // The RK87 has five ordinary usage slots. Byte 9 is a flag, not a sixth key.
    uint8_t n = 1;
    for (uint8_t i = 0; i < KEYBOARD_REPORT_KEYS && n < 6; i++) {
        if (report->keys[i]) entry->data[n++] = report->keys[i];
    }
    while (n < 6)
        entry->data[n++] = 0;
}

#ifdef EXTRAKEY_ENABLE
static void send_extra(report_extra_t *report) {
    if (state != ONLINE && !waking) return;
    if (report->report_id == REPORT_ID_CONSUMER)
        consumer = report->usage;
    else if (report->report_id == REPORT_ID_SYSTEM)
        system_usage = report->usage;
    else
        return;
    pending_report_t *entry = reserve(CMD_EXTRA);
    entry->data[0]          = consumer;
    entry->data[1]          = consumer >> 8;
    entry->data[2]          = system_usage;
    entry->data[3]          = system_usage >> 8;
}
#endif

// Both transports use the same report queue and link state.
#define BK3632_HOST_CALLBACKS           \
    .pair          = bk3632_pair,       \
    .link_state    = link_state,        \
    .disconnect    = disconnect,        \
    .busy          = busy,              \
    .keyboard_leds = keyboard_leds,     \
    .send_keyboard = send_keyboard,     \
    .can_send_nkro = can_send_nkro

static host_driver_t dongle = {
    BK3632_HOST_CALLBACKS,
    .connect = connect_dongle,
#ifdef LOW_POWER_ENABLE
    .low_power = set_power,
#endif
#ifdef EXTRAKEY_ENABLE
    .send_extra = send_extra,
#endif
};

#ifndef BK3632_DONGLE_ONLY
static host_driver_t bluetooth = {
    BK3632_HOST_CALLBACKS,
    .connect       = connect_bt,
    .profile_count = BT_PROFILES,
    .get_profile   = get_profile,
    .set_profile   = set_profile,
#ifdef LOW_POWER_ENABLE
    .low_power = set_power,
#endif
#ifdef EXTRAKEY_ENABLE
    .send_extra = send_extra,
#endif
};
#endif

bool bk3632_init(uint8_t initial_profile) {
    if (connection_host_is_available(CONNECTION_HOST_2P4GHZ)) return false;
#ifdef BK3632_DONGLE_ONLY
    (void)initial_profile;
#else
    if (connection_host_is_available(CONNECTION_HOST_BLUETOOTH)) return false;
    profile = initial_profile < BT_PROFILES ? initial_profile : 0;
#endif
    bk3632_transport_init();
#ifdef BK3632_HAS_NAMES
    init_names();
#endif
#ifndef BK3632_DONGLE_ONLY
    if (!connection_register_host(CONNECTION_HOST_BLUETOOTH, &bluetooth)) return false;
#endif
    return connection_register_host(CONNECTION_HOST_2P4GHZ, &dongle);
}

typedef enum { STATUS_CORRUPT, STATUS_OFFLINE, STATUS_ONLINE } status_t;
static status_t read_status(void) {
    begin_packet(CMD_STATUS, 6);
    transmit(); // The reply itself acknowledges this query.
    bk3632_transport_read(packet);
    if (packet[0] != 0xbb || (uint8_t)(packet[1] + packet[2] + packet[3]) != 0x55 || !(packet[2] & 0x80)) return STATUS_CORRUPT;

    uint8_t link = (packet[3] >> 5) & 3;
#ifdef LOW_POWER_ENABLE
    // Keep reports through missing replies and the dongle's search state
    // (10). A different slot or another radio mode cancels the wake burst.
    if (waking && (link != desired || !(packet[3] & 0x10))) {
        discard_pending();
        resync = true;
    }
#endif
    if (link != desired) return STATUS_OFFLINE;
    // 2101 at 0x79e3, 2149 at 0x8e97. The low bit shares the flags byte.
    uint8_t bars = ((packet[2] & 7) << 1) | (packet[3] >> 7);
    if (bars <= 10) battery = bars * 10;
    // A disconnected or pairing peer can still answer. Leave that link alone.
    missed_status = 0;
    // Bits 4:3 encode a single state. Only 11 is connected.
    if ((packet[3] & 0x18) != 0x18) return STATUS_OFFLINE;
    leds = packet[3] & 7;
    return STATUS_ONLINE;
}

static void poll_link(void) {
    last_poll = timer_read();
    battery = UINT8_MAX;
    ++missed_status;
    status_t status = read_status();
#ifdef BK3632_ASYNC_BT
    // A single malformed reply is common on Bluetooth. Pause delivery
    // until the same slot confirms the link. Never defer a valid disconnect.
    if (status == STATUS_CORRUPT && desired != DONGLE && state == ONLINE && !rechecking) {
        rechecking = true;
        return;
    }
    rechecking = false;
#endif
    if (status != STATUS_ONLINE) {
        // Ordinary disconnects still discard unsent text.
        if (state == ONLINE) resync = true;
        if (!waking) discard_pending();
        leds  = 0;
        state = missed_status >= (waking ? 25 : 5) ? WAKE : WAIT_LINK;
        return;
    }
    state = ONLINE;
    pair  = PAIR_NONE;
#ifdef LOW_POWER_ENABLE
    waking = false;
#endif
    if (resync) {
        queue_releases();
        resync = false;
    }
}

static void idle_radio(void) {
    bool send_idle = true;
#ifdef LOW_POWER_ENABLE
    resume_dongle = standby && state == ONLINE && desired == DONGLE;
#    ifdef BK3632_SKIP_IDLE_ON_DONGLE_STOP
    send_idle = !resume_dongle;
#    endif
#endif
    if (send_idle) {
        begin_packet(CMD_IDLE, 6);
        packet[3] = 1;
        transmit();
    }
    battery = UINT8_MAX;
    state   = OFF;
}

static void accept_report(void) {
#ifdef BK3632_ASYNC_BT
    awaiting_ack = false;
    retries      = 0;
#endif
    head = (head + 1) & (QUEUE_SIZE - 1);
    --count;
}

void bk3632_task(void) {
    if (state == OFF) return;
#ifdef BK3632_ASYNC_BT
    // ACK toggles for every write, so even status polls must wait.
    if (awaiting_ack) {
        if (bk3632_transport_acked()) {
            accept_report();
        } else if (timer_expired(timer_read(), retry_at)) {
            awaiting_ack = false;
            if (++retries > BT_RETRIES) {
                retries     = 0;
                retry_at    = timer_read() + RETRY_MS;
                backing_off = true;
            }
        }
        return;
    }
    if (rechecking) {
        uint16_t elapsed = timer_elapsed(last_poll);
        if (elapsed < STATUS_RECHECK_MS) return;
        if (elapsed > STATUS_GRACE_MS) {
            // A stalled task must not replay old text after a reconnect.
            discard_pending();
            resync = true;
            state  = WAIT_LINK;
        }
        poll_link();
        return;
    }
#endif
#ifdef LOW_POWER_ENABLE
    if (waking && timer_elapsed(wake_started) >= WAKE_WAIT_MS) {
        discard_pending();
        resync = true;
    }
#endif
    if (backing_off) {
        if (!timer_expired(timer_read(), retry_at)) return;
        backing_off = false;
    }

#ifdef LOW_POWER_ENABLE
    if (standby && !count && state != RELEASE_KEYS && state != RELEASE_EXTRA) {
        idle_radio();
        return;
    }
#endif

    switch (state) {
        case RELEASE_KEYS:
            begin_packet(CMD_KEYBOARD, 32);
            transmit();
#ifdef EXTRAKEY_ENABLE
            state = RELEASE_EXTRA;
#else
            state = WAKE;
#endif
            return;
        case RELEASE_EXTRA:
            begin_packet(CMD_EXTRA, 14);
            transmit();
            state = WAKE;
            return;
        case WAKE:
            if (desired == INACTIVE) {
                idle_radio();
                return;
            }
            begin_packet(CMD_WAKE, 6);
            transmit();
            state = SELECT_LINK;
#ifdef BK3632_HAS_NAMES
            if (desired != DONGLE && name_index < NAME_COUNT) {
                state = SET_NAME;
                wait_for_name();
            }
#endif
            return;
#ifdef BK3632_HAS_NAMES
        case SET_NAME:
            begin_packet(CMD_NAME, sizeof(packet));
            packet[3] = names[name_index].selector;
            packet[4] = names[name_index].length;
            memcpy(packet + 5, names[name_index].text, packet[4]);
            // Never repeat a potentially persistent write on a missed ACK.
#    ifdef BK3632_NAME_EECONFIG
            if (!transmit()) names_acked = false;
#    else
            transmit();
#    endif
            if (++name_index == NAME_COUNT) {
#    ifdef BK3632_NAME_EECONFIG
                if (names_acked) save_name_fingerprint(name_fingerprint());
#    endif
                state = SELECT_LINK;
            }
            wait_for_name();
            return;
#endif
        case SELECT_LINK:
            begin_packet(CMD_LINK, 6);
            packet[3] = pair == PAIR_REQUESTED;
            packet[4] = desired;
            if (pair == PAIR_REQUESTED) pair = PAIR_SENT;
            if (transmit()) {
                missed_status = 0;
                last_poll     = timer_read() - (waking ? WAKE_POLL_MS : 0);
                state         = WAIT_LINK;
                return;
            }
            state = WAKE;
            break;
        case WAIT_LINK:
        case ONLINE:
#ifdef LOW_POWER_ENABLE
            if (timer_elapsed(last_poll) >= (waking ? WAKE_POLL_MS : sleeping ? 1000 : POLL_MS)) {
#else
            if (timer_elapsed(last_poll) >= POLL_MS) {
#endif
                poll_link();
                return;
            }
            if (state != ONLINE || !count) return;
            pending_report_t *entry = &queue[head];
            if (entry->command == CMD_KEYBOARD) {
                begin_packet(CMD_KEYBOARD, 32);
                memcpy(packet + 3, entry->data, 6);
            } else {
                begin_packet(CMD_EXTRA, 14);
                memcpy(packet + 9, entry->data, 4);
            }
#ifdef BK3632_ASYNC_BT
            if (desired != DONGLE) {
                bk3632_transport_start(packet, finish_packet());
                if (bk3632_transport_acked()) {
                    accept_report();
                } else {
                    retry_at     = timer_read() + BK3632_BT_ACK_MS;
                    awaiting_ack = true;
                }
                return;
            }
#endif
            if (transmit()) {
                accept_report();
                return;
            }
            break;
        default:
            return;
    }

    // No spin loops when the module is absent. Leave the last report queued.
    retry_at    = timer_read() + (waking ? WAKE_POLL_MS : RETRY_MS);
    backing_off = true;
}
