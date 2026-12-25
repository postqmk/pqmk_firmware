// SPDX-License-Identifier: GPL-2.0-or-later
// Polled SH68F90 USB device. Raw HID builds share EP2 between all keyboard reports.
#include "action.h"
#include <string.h>
#include "host.h"
#include "timer.h"
#include "usb_device_state.h"
#include "sh68f90/power.h"
#ifdef RAW_ENABLE
#    include "raw_hid.h"
#    ifdef PQP_ENABLE
#        include "pqp/pqp.h"
#    endif
#    include "usb_descriptor_common.h"
#endif

__sfr __at(0x91) USBCON;
__sfr __at(0x92) USBIF1;
__sfr __at(0x93) USBIF2;
__sfr __at(0x94) USBIE1;
__sfr __at(0x95) USBIE2;
__sfr __at(0x96) USBADDR;
__sfr __at(0x97) EP0CON;
__sfr __at(0x99) EP1CON;
__sfr __at(0x9a) EP2CON;
__sfr __at(0x9b) IEP0CNT;
__sfr __at(0x9c) IEP1CNT;
__sfr __at(0x9d) IEP2CNT;
__sfr __at(0x9e) OEP0CNT;
__sfr __at(0xb1) RSTSTAT;

static __xdata __at(0x1100) volatile uint8_t ep0_fifo[8];
static __xdata __at(0x1108) volatile uint8_t ep0_in[8];
static __xdata __at(0x1120) volatile uint8_t ep1_in[16];
static __xdata __at(0x1180) volatile uint8_t ep2_in[64];

enum {
    OUT_READY = 1,
    OUT_STALL = 2,
    IN_READY  = 4,
    IN_STALL  = 8,
    BUS_RESET = 1,
    SUSPEND   = 2,
    RESUME    = 4,
    SOF       = 8,
    SETUP     = 16,
    POWER_UP  = 128,
    EP0_IN    = 1,
    EP0_OUT   = 16,
};

_Static_assert(sizeof(report_keyboard_t) == 8, "Requires a dedicated 6KRO keyboard endpoint");

#define LE16(v) ((v) & 255), ((v) >> 8)
static const uint8_t device[] = {
    18, 1, LE16(0x0110), 0, 0, 0, 8, LE16(VENDOR_ID), LE16(PRODUCT_ID), LE16(DEVICE_VER), 1, 2, 0, 1,
};

// Use the literal's array type. SDCC's UTF-16 element type can differ
// from uint16_t. The two-byte header replaces the NUL in the wire length.
#define USB_STRING(name, text)                                      \
    _Static_assert(sizeof(u"" text) <= 254, "USB string too long"); \
    static const struct {                                           \
        uint8_t          length, type;                              \
        typeof(u"" text) data;                                      \
    } name = {sizeof(u"" text), 3, u"" text}

static const uint8_t languages[] = {4, 3, LE16(0x0409)};
USB_STRING(manufacturer, MANUFACTURER);
USB_STRING(product, PRODUCT);

#ifdef RAW_ENABLE
// The two non-control IN endpoints hold 16 and 64 bytes. Reserve EP2 for
// the full NKRO bitmap. EP1 sends each 32-byte raw report in two packets.
// With no interrupt OUT endpoint the host uses SET_REPORT on EP0.
enum { RAW_SIZE = 32 };
static const uint8_t raw_report[] = {
    0x06, LE16(RAW_USAGE_PAGE), 0x09, RAW_USAGE_ID, 0xa1, 1,
    0x15, 0, 0x26, 0xff, 0, 0x75, 8, 0x95, RAW_SIZE,
    0x09, 0x62, 0x81, 2, 0x09, 0x63, 0x91, 2, 0xc0,
};
#endif

static const uint8_t hid_report[] = {
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01,                                                          // Desktop keyboard
#ifdef RAW_ENABLE
    0x85, REPORT_ID_KEYBOARD,
#endif
    0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0,    0x25, 1, 0x75, 1, 0x95, 8, 0x81, 2,          // Modifiers
    0x95, 1,    0x75, 8,    0x81, 1,                                                             // Reserved
    0x05, 8,    0x19, 1,    0x29, 5,    0x95, 5,    0x75, 1, 0x91, 2, 0x95, 1, 0x75, 3, 0x91, 1, // LEDs and padding
    0x05, 7,    0x19, 0,    0x2a, 0xff, 0,    0x26, 0xff, 0, 0x75, 8, 0x95, 6, 0x81, 0, 0xc0,    // Six key usages
#ifndef RAW_ENABLE
};
#endif
#if defined(NKRO_ENABLE) || defined(EXTRAKEY_ENABLE) || defined(RAW_ENABLE) || defined(MOUSE_ENABLE)
#    define HAS_EP2
#    define INTERFACES 2
#else
#    define INTERFACES 1
#endif

// clang-format off
#ifdef HAS_EP2
#    ifndef RAW_ENABLE
static const uint8_t shared_hid_report[] = {
#    endif
#    ifdef EXTRAKEY_ENABLE
    0x05, 1, 0x09, 0x80, 0xa1, 1, 0x85, REPORT_ID_SYSTEM,      // System Control
    0x19, 1, 0x2a, LE16(0x8f), 0x15, 1, 0x26, LE16(0x8f),
    0x95, 1, 0x75, 16, 0x81, 0, 0xc0,
    0x05, 0x0c, 0x09, 1, 0xa1, 1, 0x85, REPORT_ID_CONSUMER,    // Consumer Control
    0x19, 1, 0x2a, LE16(0x2a0), 0x15, 1, 0x26, LE16(0x2a0),
    0x95, 1, 0x75, 16, 0x81, 0, 0xc0,
#    endif
#    ifdef MOUSE_ENABLE
    0x05, 1, 0x09, 2, 0xa1, 1, 0x85, REPORT_ID_MOUSE,          // Mouse
    0x09, 1, 0xa1, 0,                                          // Pointer
    0x05, 9, 0x19, 1, 0x29, 8, 0x15, 0, 0x25, 1,
    0x75, 1, 0x95, 8, 0x81, 2,                                // Eight buttons
    0x05, 1, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,              // X, Y, wheel
    0x15, 0x81, 0x25, 127, 0x75, 8, 0x95, 3, 0x81, 6,
    0x05, 0x0c, 0x0a, 0x38, 2, 0x95, 1, 0x81, 6, 0xc0, 0xc0, // AC Pan
#    endif
#    ifdef NKRO_ENABLE
    0x05, 1, 0x09, 6, 0xa1, 1, 0x85, REPORT_ID_NKRO,
    0x05, 7, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0, 0x25, 1,
    0x95, 8, 0x75, 1, 0x81, 2,                                // Modifiers
    0x19, 0, 0x29, (uint8_t)(NKRO_REPORT_BITS * 8 - 1),
    0x95, (uint8_t)(NKRO_REPORT_BITS * 8), 0x81, 2,             // Key bitmap
    0x05, 8, 0x19, 1, 0x29, 5, 0x95, 5, 0x91, 2,              // LEDs
    0x95, 1, 0x75, 3, 0x91, 1, 0xc0,
#    endif
};
#endif

static const uint8_t configuration[] = {
    9, 2, LE16(9 + 25 * INTERFACES), INTERFACES, 1, 0, 0xa0, 50, // Bus powered, remote wake capable
    9, 4, 0, 0, 1, 3, 1, 1, 0,                                   // Boot keyboard
    9, 0x21, LE16(0x0111), 0, 1, 0x22, LE16(sizeof(hid_report)),
#ifdef RAW_ENABLE
    7, 5, 0x82, 3, LE16(sizeof(report_nkro_t)), 1,
    9, 4, 1, 0, 1, 3, 0, 0, 0,                                   // Raw HID
    9, 0x21, LE16(0x0111), 0, 1, 0x22, LE16(sizeof(raw_report)),
    7, 5, 0x81, 3, LE16(sizeof(ep1_in)), 1,
#else
    7, 5, 0x81, 3, LE16(8), 1,
#ifdef HAS_EP2
    9, 4, 1, 0, 1, 3, 0, 0, 0,                                   // Shared HID
    9, 0x21, LE16(0x0111), 0, 1, 0x22, LE16(sizeof(shared_hid_report)),
    7, 5, 0x82, 3, LE16(sizeof(report_nkro_t)), 1,
#endif
#endif
};
// clang-format on
// SH68F90 §8.4.3, USBCON. Hardware times the 5 ms resume pulse.
enum { GOSUSP = 1, WKUP = 2 };
static bool     remote_wakeup;
static uint16_t suspended_at;
static enum { WAKE_IDLE, WAKE_ARMED, WAKE_PENDING } wake_state;

// Only new USB input reports qualify. Wireless traffic, LED updates,
// all-up reports, idle resends and reports queued before suspend do not.
static void request_wakeup(const uint8_t *payload, uint8_t n) {
    if (wake_state != WAKE_ARMED) return;
    while (n--) {
        if (*payload++) {
            wake_state = WAKE_PENDING;
            return;
        }
    }
}

static uint8_t configured;
static uint8_t pending_address;
static enum { IDLE, READ_DATA, WRITE_LEDS, WRITE_NKRO_LEDS, WRITE_KEYBOARD_LEDS, WRITE_RAW, ADDRESS_PENDING } control;
static const uint8_t *cursor;
static uint8_t        remaining;
static bool           terminate;
static uint8_t        reply[2];

// Preserve short taps while the previous report is still owned by the SIE.
// On overflow replace only the newest report so a release is never lost.
#define QUEUE_SIZE 8u
static report_keyboard_t reports[QUEUE_SIZE];
static uint8_t           head, queued;
static uint16_t          last_sent;

static uint8_t latest_report(void) {
    return (head + queued + QUEUE_SIZE - 1) & (QUEUE_SIZE - 1);
}

#ifdef SEND_STRING_ENABLE
static void poll_keyboard(void);
static bool in_timed_out;

// Synchronous macros can fill a FIFO in one scan. Give the host two full
// 1 ms frames to consume the previous packet. On timeout, keep the old
// overflow policy for the rest of this scan instead of waiting per key.
static bool wait_for_in(bool shared_report) {
    if (in_timed_out || !configured || usb_device_state_get_configure_state() == USB_DEVICE_STATE_SUSPEND) return false;
#    ifdef RAW_ENABLE
    if (shared_report && usb_device_state_get_protocol() == USB_PROTOCOL_BOOT) return false;
#    endif
    uint16_t start = timer_read();
    do {
        if (USBIF1 & (BUS_RESET | POWER_UP | SUSPEND | SETUP)) return false;
#    ifdef RAW_ENABLE
        uint8_t status = EP2CON;
#    else
        uint8_t status = shared_report ? EP2CON : EP1CON;
#    endif
        if (status & IN_STALL) return false;
        if (!(status & IN_READY)) return true;
        RSTSTAT = 0;
    } while (timer_elapsed(start) < 3);
    in_timed_out = true;
    return false;
}
#endif

static void send_keyboard(report_keyboard_t *report) {
#ifdef SEND_STRING_ENABLE
    if (queued == QUEUE_SIZE && wait_for_in(false)) poll_keyboard();
#endif
    request_wakeup((const uint8_t *)report, sizeof(*report));
    if (queued < QUEUE_SIZE) ++queued;
    reports[latest_report()] = *report;
}

#ifdef HAS_EP2
_Static_assert(sizeof(report_nkro_t) <= sizeof(ep2_in), "NKRO must fit in one EP2 transfer");
_Static_assert(sizeof(report_extra_t) == 3, "Expected ID and little-endian usage");

_Static_assert(REPORT_ID_NKRO < 8 && REPORT_ID_SYSTEM < 8 && REPORT_ID_CONSUMER < 8, "Shared report IDs must fit the pending mask");
static const uint8_t shared_ids[] = {
#    ifdef EXTRAKEY_ENABLE
    REPORT_ID_SYSTEM,
    REPORT_ID_CONSUMER,
#    endif
#    ifdef NKRO_ENABLE
    REPORT_ID_NKRO,
#    endif
#    ifdef MOUSE_ENABLE
    REPORT_ID_MOUSE,
#    endif
};

// Retain each report separately for GET_REPORT, idle repeats and recovery
// after a halt. The FIFO preserves ordering between key and media events.
typedef struct {
    uint8_t  idle;
    uint16_t sent;
} shared_state_t;
static __xdata shared_state_t shared[ARRAY_SIZE(shared_ids)];
static uint8_t                fifo[QUEUE_SIZE][sizeof(report_nkro_t)];
static uint8_t                first, pending, next_idle;

static uint8_t report_size(uint8_t id) {
#    ifdef MOUSE_ENABLE
    if (id == REPORT_ID_MOUSE) return sizeof(report_mouse_t);
#    endif
    return id == REPORT_ID_NKRO ? sizeof(report_nkro_t) : sizeof(report_extra_t);
}

// Called only for IDs in shared_ids. Keep the FIFO uniform, but size
// each persistent snapshot to its actual report, including the ID.
static uint8_t *report_data(uint8_t id) {
#    ifdef MOUSE_ENABLE
    static uint8_t mouse[sizeof(report_mouse_t)];
    if (id == REPORT_ID_MOUSE) return mouse;
#    endif
#    ifdef EXTRAKEY_ENABLE
    static uint8_t system_report[sizeof(report_extra_t)], consumer_report[sizeof(report_extra_t)];
    if (id == REPORT_ID_SYSTEM) return system_report;
    if (id == REPORT_ID_CONSUMER) return consumer_report;
#    endif
#    ifdef NKRO_ENABLE
    static uint8_t nkro[sizeof(report_nkro_t)];
    if (id == REPORT_ID_NKRO) return nkro;
#    endif
    return NULL;
}

static __xdata shared_state_t *find_report(uint8_t id) {
    for (uint8_t i = 0; i < ARRAY_SIZE(shared_ids); ++i)
        if (shared_ids[i] == id) return &shared[i];
    return NULL;
}

static void enqueue(const uint8_t *data) {
    memcpy(fifo[(first + pending) & (QUEUE_SIZE - 1)], data, report_size(*data));
    ++pending;
}

static void resubmit_shared(uint8_t mask) {
    first = pending = 0;
    for (uint8_t i = 0; i < ARRAY_SIZE(shared_ids); ++i)
        if (mask & (1u << shared_ids[i])) enqueue(report_data(shared_ids[i]));
}

// Collapse only pending IDs. A large keyboard chord must not replay
// unrelated system or consumer controls ahead of the new key state.
static void coalesce_shared(uint8_t mask) {
    for (uint8_t i = 0; i < pending; ++i)
        mask |= 1u << fifo[(first + i) & (QUEUE_SIZE - 1)][0];
    resubmit_shared(mask);
}

static void poll_shared(void);

static void send_shared(const uint8_t *data) {
    uint8_t *current = report_data(*data);
    if (!current) return;
#    ifdef SEND_STRING_ENABLE
    if (pending == QUEUE_SIZE && wait_for_in(true)) poll_shared();
#    endif
    request_wakeup(data + 1, report_size(*data) - 1);
    memcpy(current, data, report_size(*data));
    // On overflow preserve the final state of every ID, especially releases.
    if (pending == QUEUE_SIZE)
        coalesce_shared(1u << *data);
    else
        enqueue(data);
}

#    ifdef MOUSE_ENABLE
_Static_assert(sizeof(report_mouse_t) == 6 && offsetof(report_mouse_t, buttons) == 1, "Requires shared 8-bit mouse reports");
static void send_mouse(report_mouse_t *report) {
    // clear_keyboard also releases the mouse on keyboard protocol changes.
    // Avoid queuing a duplicate neutral packet after the NKRO release.
    if (!(report->buttons | report->x | report->y | report->v | report->h) && !report_data(REPORT_ID_MOUSE)[1]) return;
    send_shared((const uint8_t *)report);
    // Relative motion belongs only to this FIFO entry. GET_REPORT,
    // idle repeats and stall recovery must preserve only button state.
    memset(report_data(REPORT_ID_MOUSE) + 2, 0, sizeof(report_mouse_t) - 2);
}
#    endif
#    ifdef EXTRAKEY_ENABLE
static void send_extra(report_extra_t *report) {
    send_shared((const uint8_t *)report);
}
#    endif
#    ifdef NKRO_ENABLE
static void send_nkro(report_nkro_t *report) {
    send_shared((const uint8_t *)report);
}
#    endif

static void poll_shared(void) {
    if (EP2CON & (IN_READY | IN_STALL)) return;
    if (!pending) {
        // Check one ID per pass. A short idle interval must not starve others.
        uint8_t                 index   = next_idle;
        __xdata shared_state_t *current = &shared[index];
        if (++next_idle == ARRAY_SIZE(shared_ids)) next_idle = 0;
        if (!current->idle || timer_elapsed(current->sent) < (uint16_t)current->idle * 4) return;
        enqueue(report_data(shared_ids[index]));
    }
    const uint8_t *data = fifo[first];
    uint8_t        n    = report_size(*data);
    for (uint8_t i = 0; i < n; ++i)
        ep2_in[i] = data[i];
    IEP2CNT = (IEP2CNT & 0x80) | n;
    EP2CON |= IN_READY;
    find_report(*data)->sent = timer_read();
    first                    = (first + 1) & (QUEUE_SIZE - 1);
    --pending;
}
#endif

#ifdef RAW_ENABLE
static uint8_t raw_out[RAW_SIZE], raw_in[RAW_SIZE];
static uint8_t raw_received, raw_remaining, raw_idle;

#    ifdef PQP_ENABLE
// An event must never preempt a control write or either half of a reply.
bool pqp_usb_idle(void) {
    return configured && control != WRITE_RAW && !raw_received && !raw_remaining && !(EP1CON & (IN_READY | IN_STALL)) &&
           usb_device_state_get_configure_state() == USB_DEVICE_STATE_CONFIGURED;
}
#    endif

static void send_raw(uint8_t *data, uint8_t length) {
    if (!configured || length != RAW_SIZE || raw_remaining) return;
    memcpy(raw_in, data, RAW_SIZE);
    raw_remaining = RAW_SIZE;
}

static host_driver_t driver;

void raw_hid_task(void) {
    if (!configured || usb_device_state_get_configure_state() == USB_DEVICE_STATE_SUSPEND) return;
    if (raw_received == RAW_SIZE) {
        raw_received = 0;
        raw_hid_receive_from(&driver, raw_out, RAW_SIZE);
    }
    if (!raw_remaining || (EP1CON & (IN_READY | IN_STALL))) return;
    for (uint8_t i = 0; i < sizeof(ep1_in); ++i)
        ep1_in[i] = raw_in[RAW_SIZE - raw_remaining + i];
    raw_remaining -= sizeof(ep1_in);
    IEP1CNT = (IEP1CNT & 0xe0) | sizeof(ep1_in);
    EP1CON |= IN_READY;
}
#endif

static host_driver_t driver = {
#ifdef RAW_ENABLE
    .send_raw_hid = send_raw,
#endif
    .keyboard_leds = usb_device_state_get_leds,
    .send_keyboard = send_keyboard,
#ifdef MOUSE_ENABLE
    .send_mouse = send_mouse,
#endif
#ifdef NKRO_ENABLE
    .send_nkro = send_nkro,
#endif
#ifdef EXTRAKEY_ENABLE
    .send_extra = send_extra,
#endif
};

// Changing formats invalidates the core's previous report. Release the old
// view while it is still active, without clearing a selected wireless host.
static void set_protocol(uint8_t protocol) {
#ifdef NKRO_ENABLE
    if (usb_device_state_get_protocol() != protocol && host_get_active_driver() == &driver) {
        clear_keyboard();
        // Discard pending presses from the old format but keep its release.
        if (protocol == USB_PROTOCOL_BOOT) {
            coalesce_shared(0);
        } else if (queued) {
            head   = latest_report();
            queued = 1;
        }
    }
#endif
#ifdef RAW_ENABLE
    // Boot protocol has no IDs. Never deliver a queued report in the
    // previous format after changing protocol.
    if (usb_device_state_get_protocol() != protocol) {
        EP2CON &= ~IN_READY;
        pending = first = 0;
        head = latest_report();
        queued = 1;
    }
#endif
    usb_device_state_set_protocol(protocol);
}

static void poll_keyboard(void) {
#ifdef RAW_ENABLE
    if (EP2CON & (IN_READY | IN_STALL)) return;
#else
    if (EP1CON & (IN_READY | IN_STALL)) return;
#endif

    if (!queued) {
        uint8_t idle = usb_device_state_get_idle_rate();
        if (!idle || timer_elapsed(last_sent) < (uint16_t)idle * 4) return;
        head   = latest_report();
        queued = 1;
    }
    const uint8_t *data = (const uint8_t *)&reports[head];
#ifdef RAW_ENABLE
    uint8_t offset = usb_device_state_get_protocol() == USB_PROTOCOL_REPORT;
    if (offset) ep2_in[0] = REPORT_ID_KEYBOARD;
    for (uint8_t i = 0; i < 8; ++i)
        ep2_in[offset + i] = data[i];
    IEP2CNT = (IEP2CNT & 0x80) | (8 + offset);
    EP2CON |= IN_READY;
#else
    for (uint8_t i = 0; i < 8; ++i)
        ep1_in[i] = data[i];
    IEP1CNT = (IEP1CNT & 0xe0) | 8;
    EP1CON |= IN_READY;
#endif
    head = (head + 1) & (QUEUE_SIZE - 1);
    --queued;
    last_sent = timer_read();
}

// Hardware reuses the same eight bytes for SETUP and OUT. Keep a stable
// copy for request decoding and finish consuming OUT before rearming it.
static uint8_t ep0_out[8];

static void read_ep0(void) {
    for (uint8_t i = 0; i < sizeof(ep0_out); ++i)
        ep0_out[i] = ep0_fifo[i];
}

static void transmit(uint8_t count) {
    IEP0CNT = (IEP0CNT & 0xf0) | count;
    EP0CON |= OUT_READY | IN_READY;
}

static void stall(void) {
    control = IDLE;
    EP0CON |= OUT_READY | OUT_STALL | IN_STALL;
}

static void next_packet(void) {
    uint8_t n = remaining > 8 ? 8 : remaining;
    for (uint8_t i = 0; i < n; ++i)
        ep0_in[i] = *cursor++;
    remaining -= n;
    if (!remaining && (!terminate || n < 8)) control = IDLE;
    transmit(n);
}

static void respond(const uint8_t *data, uint8_t size) {
    uint16_t requested = ep0_out[6] | ((uint16_t)ep0_out[7] << 8);
    cursor             = data;
    remaining          = requested < size ? requested : size;
    // End short transfers that land on an 8-byte boundary with an empty packet.
    terminate = size < requested;
    control   = READ_DATA;
    next_packet();
}

enum {
    GET_STATUS        = 0,
    CLEAR_FEATURE     = 1,
    SET_FEATURE       = 3,
    SET_ADDRESS       = 5,
    GET_DESCRIPTOR    = 6,
    GET_CONFIGURATION = 8,
    SET_CONFIGURATION = 9,
    GET_INTERFACE     = 10,
    SET_INTERFACE     = 11,
    HID_GET_REPORT    = 1,
    HID_GET_IDLE      = 2,
    HID_GET_PROTOCOL  = 3,
    HID_SET_REPORT    = 9,
    HID_SET_IDLE      = 10,
    HID_SET_PROTOCOL  = 11,
};

#ifdef HAS_EP2
static void shared_request(uint8_t type, uint8_t request, uint8_t id, uint8_t high) {
    __xdata shared_state_t *current = find_report(id);
    if (type == 0x21 && request == HID_SET_IDLE && !id) {
        for (uint8_t i = 0; i < ARRAY_SIZE(shared_ids); ++i)
            shared[i].idle = high;
        transmit(0);
    } else if (!current) {
        stall();
    } else if (type == 0x21 && request == HID_SET_IDLE) {
        current->idle = high;
        transmit(0);
    } else if (type == 0xa1 && request == HID_GET_IDLE && !high) {
        reply[0] = current->idle;
        respond(reply, 1);
    } else if (type == 0xa1 && request == HID_GET_REPORT && high == 1) {
        // Snapshot the report across multiple EP0 packets.
        static uint8_t snapshot[sizeof(report_nkro_t)];
        uint8_t        n = report_size(id);
        memcpy(snapshot, report_data(id), n);
        respond(snapshot, n);
    } else if (id == REPORT_ID_NKRO && high == 2 && type == 0xa1 && request == HID_GET_REPORT) {
        reply[0] = id;
        reply[1] = usb_device_state_get_leds();
        respond(reply, 2);
    } else if (id == REPORT_ID_NKRO && high == 2 && type == 0x21 && request == HID_SET_REPORT && ep0_out[6] == 2 && !ep0_out[7]) {
        control = WRITE_NKRO_LEDS;
        EP0CON |= OUT_READY;
    } else {
        stall();
    }
}
#endif

static void setup_request(void) {
    uint8_t type = ep0_out[0], request = ep0_out[1];
    uint8_t value = ep0_out[2], high = ep0_out[3], index = ep0_out[4];
    control = IDLE;
    EP0CON &= 0xc0; // A new SETUP supersedes both directions of the old transfer.
    // String descriptors use the full wIndex for the language ID.
    if (type == 0x80 && request == GET_DESCRIPTOR && high == 3) {
        uint16_t lang = index | ((uint16_t)ep0_out[5] << 8);
        if (value == 0 && lang == 0) {
            respond(languages, sizeof(languages));
        } else if (value == 1 && lang == 0x0409) {
            respond((const uint8_t *)&manufacturer, manufacturer.length);
        } else if (value == 2 && lang == 0x0409) {
            respond((const uint8_t *)&product, product.length);
        } else {
            stall();
        }
        return;
    }
    if (ep0_out[5]) {
        stall();
        return;
    }

    if (type == 0x80 && request == GET_DESCRIPTOR && !value && !index) {
        if (high == 1) {
            respond(device, sizeof(device));
            return;
        }
        if (high == 2) {
            respond(configuration, sizeof(configuration));
            return;
        }
    }
    if (type == 0x81 && request == GET_DESCRIPTOR && !value && index < INTERFACES) {
        if (high == 0x21) {
            respond(configuration + 18 + 25 * index, 9);
            return;
        }
        if (high == 0x22) {
#ifdef HAS_EP2
            if (index) {
#    ifdef RAW_ENABLE
                respond(raw_report, sizeof(raw_report));
#    else
                respond(shared_hid_report, sizeof(shared_hid_report));
#    endif
                return;
            }
#endif
            respond(hid_report, sizeof(hid_report));
            return;
        }
    }
    if (type == 0 && request == SET_ADDRESS && !index && !high && value < 128) {
        pending_address = value;
        control         = ADDRESS_PENDING;
        transmit(0);
        return;
    }
    if (type == 0 && request == SET_CONFIGURATION && !index && !high && value <= 1) {
        if (!value) remote_wakeup = false;
#ifdef PQP_ENABLE
        pqp_cancel();
#endif
        configured = value;
        EP1CON     = 0;
#ifdef HAS_EP2
        EP2CON = 0;
        resubmit_shared(0xff);
#    ifdef RAW_ENABLE
        raw_remaining = raw_received = 0;
#    endif
#endif
        // Start with just the most recent state, including keys held at enumeration.
        head   = latest_report();
        queued = 1;
        usb_device_state_set_configuration(value, value);
        transmit(0);
        return;
    }
    if (type == 0x80 && request == GET_CONFIGURATION && !index) {
        respond(&configured, 1);
        return;
    }
    if (type == 0 && configured && (request == SET_FEATURE || request == CLEAR_FEATURE) &&
        value == 1 && !high && !index && !ep0_out[6] && !ep0_out[7]) {
        remote_wakeup = request == SET_FEATURE;
        transmit(0);
        return;
    }
    if (request == GET_STATUS && ((type == 0x80 && !index) || (type == 0x81 && index < INTERFACES) || (type == 0x82 && (index == 0 || index == 0x80)))) {
        reply[0] = type == 0x80 && remote_wakeup ? 2 : 0;
        reply[1] = 0;
        respond(reply, 2);
        return;
    }
    if (index >= 0x81 && index <= 0x80 + INTERFACES && !value && !high) {
        if (type == 0x82 && request == GET_STATUS) {
            reply[0] = !!((index == 0x81 ? EP1CON : EP2CON) & IN_STALL);
            reply[1] = 0;
            respond(reply, 2);
            return;
        }
        if (type == 2 && (request == CLEAR_FEATURE || request == SET_FEATURE)) {
            // CLEAR_FEATURE resets the endpoint toggle. Resend the latest
            // state for each report so a discarded release cannot stick.
            if (index == 0x81) {
                if (request == SET_FEATURE) {
                    EP1CON |= IN_STALL;
                } else {
                    EP1CON = 0;
#ifdef RAW_ENABLE
                    raw_remaining = 0;
#else
                    head   = latest_report();
                    queued = 1;
#endif
                }
            }
#ifdef HAS_EP2
            else if (request == SET_FEATURE) {
                EP2CON |= IN_STALL;
            } else {
                EP2CON = 0;
                resubmit_shared(0xff);
#    ifdef RAW_ENABLE
                head   = latest_report();
                queued = 1;
#    endif
            }
#endif
            transmit(0);
            return;
        }
    }
    if (index >= INTERFACES) {
        stall();
        return;
    }
    if (type == 0x81 && request == GET_INTERFACE) {
        reply[0] = 0;
        respond(reply, 1);
        return;
    }
    if (type == 1 && request == SET_INTERFACE && !value && !high) {
        transmit(0);
        return;
    }
#ifdef RAW_ENABLE
    if (index == 1) {
        if (type == 0x21 && request == HID_SET_REPORT && !value && high == 2 && configured &&
            ep0_out[6] == RAW_SIZE && !ep0_out[7] && !raw_remaining) {
            raw_received = 0;
            control = WRITE_RAW;
            EP0CON |= OUT_READY;
        } else if (type == 0x21 && request == HID_SET_IDLE && !value) {
            raw_idle = high;
            transmit(0);
        } else if (type == 0xa1 && request == HID_GET_IDLE && !value && !high) {
            respond(&raw_idle, 1);
        } else {
            stall();
        }
        return;
    }
    if (usb_device_state_get_protocol() == USB_PROTOCOL_REPORT) {
        if (type == 0x21 && request == HID_SET_IDLE && !value) {
            usb_device_state_set_idle_rate(high);
            shared_request(type, request, value, high);
            return;
        }
        if (value == REPORT_ID_KEYBOARD && (type == 0x21 || type == 0xa1)) {
            if (request == HID_SET_REPORT && type == 0x21 && high == 2 && ep0_out[6] == 2 && !ep0_out[7]) {
                control = WRITE_KEYBOARD_LEDS;
                EP0CON |= OUT_READY;
                return;
            }
            if (request == HID_GET_REPORT && type == 0xa1 && high == 1) {
                static uint8_t snapshot[9];
                snapshot[0] = REPORT_ID_KEYBOARD;
                memcpy(snapshot + 1, &reports[latest_report()], 8);
                respond(snapshot, sizeof(snapshot));
                return;
            }
            if (request == HID_GET_REPORT && type == 0xa1 && high == 2) {
                reply[0] = value;
                reply[1] = usb_device_state_get_leds();
                respond(reply, 2);
                return;
            }
            if (request == HID_GET_IDLE || request == HID_SET_IDLE) value = 0;
        } else if (value && request != HID_SET_PROTOCOL) {
            shared_request(type, request, value, high);
            return;
        }
    }
#elif defined(HAS_EP2)
    if (index) {
        shared_request(type, request, value, high);
        return;
    }
#endif
    if (type == 0xa1) {
        if (request == HID_GET_REPORT && !value && high == 1) {
            respond((const uint8_t *)&reports[latest_report()], 8);
            return;
        }
        if (request == HID_GET_REPORT && !value && high == 2)
            reply[0] = usb_device_state_get_leds();
        else if (request == HID_GET_IDLE && !value)
            reply[0] = usb_device_state_get_idle_rate();
        else if (request == HID_GET_PROTOCOL)
            reply[0] = usb_device_state_get_protocol();
        else {
            stall();
            return;
        }
        respond(reply, 1);
        return;
    }
    if (type == 0x21) {
        if (request == HID_SET_REPORT && high == 2 && !value && ep0_out[6] == 1 && !ep0_out[7]) {
            control = WRITE_LEDS;
            EP0CON |= OUT_READY;
            return;
        }
        if (request == HID_SET_IDLE && !value)
            usb_device_state_set_idle_rate(high);
        else if (request == HID_SET_PROTOCOL && !high && value <= 1)
            set_protocol(value);
        else {
            stall();
            return;
        }
        transmit(0);
        return;
    }
    stall();
}

static void reset_bus(void) {
#ifdef PQP_ENABLE
    pqp_cancel();
#endif
    remote_wakeup = false;
    wake_state    = WAKE_IDLE;
#ifdef RAW_ENABLE
    raw_remaining = raw_received = raw_idle = 0;
#endif
    USBADDR = 0;
    USBIF2  = 0;
    EP0CON  = OUT_READY;
    EP1CON  = 0;
#ifdef HAS_EP2
    EP2CON = 0;
    for (uint8_t i = 0; i < ARRAY_SIZE(shared_ids); ++i) {
        report_data(shared_ids[i])[0] = shared_ids[i];
        shared[i].idle                 = 0;
    }
#endif
    control    = IDLE;
    configured = 0;
    usb_device_state_set_reset();
    set_protocol(USB_PROTOCOL_REPORT);
    usb_device_state_set_idle_rate(0);
    usb_device_state_set_leds(0);
}

void protocol_setup(void) {
    usb_device_state_init();
}

void protocol_pre_init(void) {
    host_set_driver(&driver);
}

void protocol_post_init(void) {
    // Match the vendor event enables, but leave the CPU interrupt disabled.
    reset_bus();
    USBIE1 = 0x5f;
    USBIE2 = EP0_IN | EP0_OUT;
    USBCON = 0xc0;
}

#ifdef LOW_POWER_ENABLE
#    include "sh68f90/power.h"
static bool     usb_active;
static uint16_t last_frame;

inline bool sh68f90_usb_active(void) {
    return usb_active;
}

void sh68f90_usb_standby(bool wake) {
    USBCON |= GOSUSP; // GOSUSP before switching off the PLL.
    if (wake) {
        // Keep the regulator and USB block on to detect cable insertion.
        USBIE2 = 0;
        USBIE1 = POWER_UP | RESUME | BUS_RESET;
    } else {
        USBCON &= 0x3b;
    }
}

void sh68f90_usb_resume(void) {
    USBIF1 = 0;
    protocol_post_init();
}
#endif

void protocol_pre_task(void) {
    RSTSTAT = 0;
    uint8_t  flags = USBIF1;
    uint16_t now   = timer_read();
#ifdef LOW_POWER_ENABLE
    // A live USB bus also vetoes standby if cable sense is unreliable.
    if (flags & (BUS_RESET | SETUP | RESUME | SOF)) {
        last_frame = now;
        usb_active = true;
    } else if (usb_active && TIMER_DIFF_16(now, last_frame) >= 1000) {
        usb_active = false;
    }
#endif
    if (flags & (BUS_RESET | POWER_UP)) {
        USBIF1 &= ~(BUS_RESET | POWER_UP);
        USBCON = (USBCON & ~(GOSUSP | WKUP)) | 0x20;
        for (volatile uint8_t i = 0; i < 6; ++i) {
        }
        USBCON &= ~0x20;
        reset_bus();
        return;
    }
    if ((flags & SUSPEND) && usb_device_state_get_configure_state() != USB_DEVICE_STATE_SUSPEND) {
#ifdef PQP_ENABLE
        pqp_cancel();
#endif
        USBCON |= GOSUSP;
        suspended_at = now;
        wake_state   = configured && remote_wakeup ? WAKE_ARMED : WAKE_IDLE;
        usb_device_state_set_suspend(configured, configured);
    }
    // A delayed poll can see the last SOF before suspend. Require a fresh
    // SOF to resume unless the host explicitly signals RESUME or SETUP.
    bool resume = (flags & (RESUME | SETUP)) || (flags & (SUSPEND | SOF)) == SOF;
    if (resume && usb_device_state_get_configure_state() == USB_DEVICE_STATE_SUSPEND) {
        USBCON &= ~(GOSUSP | WKUP);
        wake_state = WAKE_IDLE;
        usb_device_state_set_resume(configured, configured);
    }
    USBIF1 &= ~(flags & (SUSPEND | RESUME | SOF));

    uint8_t events = USBIF2;
    // A SETUP and the previous status ACK can arrive between two polls.
    if ((events & EP0_IN) && control == ADDRESS_PENDING) {
        USBADDR = pending_address;
        control = IDLE;
    }
    if (flags & SETUP) {
        read_ep0();
        // SH68F90 Table 8.13 requires SETUPIF clear before clearing OVERIF.
        USBIF1 &= ~SETUP;
        USBIF1 &= ~0x60;
        USBIF2 &= ~(EP0_IN | EP0_OUT);
        setup_request();
        return;
    }
    USBIF2 &= ~events;
    if (events & EP0_OUT) {
#ifdef RAW_ENABLE
        if (control == WRITE_RAW) {
            if ((OEP0CNT & 15) != sizeof(ep0_out)) {
                stall();
                return;
            }
            read_ep0();
            for (uint8_t i = 0; i < sizeof(ep0_out); ++i)
                raw_out[raw_received++] = ep0_out[i];
            if (raw_received == RAW_SIZE) {
                control = IDLE;
                transmit(0);
            } else {
                EP0CON |= OUT_READY;
            }
            return;
        }
#endif
        if (control == WRITE_NKRO_LEDS || control == WRITE_LEDS || control == WRITE_KEYBOARD_LEDS) {
            uint8_t offset = control != WRITE_LEDS;
            uint8_t id = control == WRITE_NKRO_LEDS ? REPORT_ID_NKRO : REPORT_ID_KEYBOARD;
            read_ep0();
            if ((OEP0CNT & 15) != offset + 1 || (offset && ep0_out[0] != id)) {
                stall();
                return;
            }
            usb_device_state_set_leds(ep0_out[offset]);
            transmit(0);
        } else {
            EP0CON |= OUT_READY;
        }
        control = IDLE;
    }
    if ((events & EP0_IN) && control == READ_DATA) next_packet();
}

void protocol_post_task(void) {
#ifdef SEND_STRING_ENABLE
    in_timed_out = false;
#endif
    if (!configured) return;
    if (usb_device_state_get_configure_state() == USB_DEVICE_STATE_SUSPEND) {
        // Allow five whole ms of idle even if suspend fell on a timer tick.
        if (wake_state == WAKE_PENDING && timer_elapsed(suspended_at) >= 6) {
            wake_state = WAKE_IDLE;
            USBCON |= WKUP;
        }
        return;
    }
    poll_keyboard();
#ifdef RAW_ENABLE
    if (usb_device_state_get_protocol() == USB_PROTOCOL_BOOT) return;
#endif
#ifdef HAS_EP2
    poll_shared();
#endif
}
