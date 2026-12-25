// SPDX-License-Identifier: GPL-2.0-or-later
// Software SPI, MSB first. WAKE precedes CS and ACK toggles after a write.
#include "bk3632.h"
#include "wait.h"

#ifdef BK3632_CUSTOM_PINS
#    include "bk3632_pins.h"
#else
#    include "gpio.h"
#    define BK_DELAY(us) wait_us(us)
#    define BK_CLOCK(high) gpio_write_pin(BK3632_SCK_PIN, high)
#    define BK_DATA(high) gpio_write_pin(BK3632_MOSI_PIN, high)
#    define BK_CS(high) gpio_write_pin(BK3632_CS_PIN, high)
#    define BK_WAKE(high) gpio_write_pin(BK3632_WAKE_PIN, high)
#    define BK_ACK() gpio_read_pin(BK3632_ACK_PIN)
#    define BK_INPUT() gpio_read_pin(BK3632_MISO_PIN)

static void release_pins(void) {
    gpio_set_pin_input_high(BK3632_SCK_PIN);
    gpio_set_pin_input_high(BK3632_MOSI_PIN);
    gpio_set_pin_input_high(BK3632_CS_PIN);
    gpio_set_pin_input_high(BK3632_WAKE_PIN);
}

static void drive_pins(void) {
    BK_CLOCK(true);
    BK_DATA(true);
    BK_CS(true);
    BK_WAKE(true);
    gpio_set_pin_output(BK3632_SCK_PIN);
    gpio_set_pin_output(BK3632_MOSI_PIN);
    gpio_set_pin_output(BK3632_CS_PIN);
    gpio_set_pin_output(BK3632_WAKE_PIN);
}

static void init_pins(void) {
    gpio_set_pin_input_high(BK3632_MISO_PIN);
    gpio_set_pin_input_high(BK3632_ACK_PIN);
    release_pins();
}
#endif

// Defaults in microseconds. Custom pins can supply their own BK_DELAY unit.
#ifndef BK3632_CS_DELAY
#    define BK3632_CS_DELAY 10
#endif
#ifndef BK3632_ACK_ATTEMPTS
#    define BK3632_ACK_ATTEMPTS 60
#endif
#ifndef BK3632_ACK_DELAY
#    define BK3632_ACK_DELAY 30
#endif
_Static_assert(BK3632_ACK_ATTEMPTS > 0 && BK3632_ACK_ATTEMPTS <= UINT8_MAX, "Invalid ACK attempt count");

void bk3632_transport_init(void) {
    init_pins();
}

static bool select_radio(void) {
    drive_pins();
    BK_WAKE(false);
    BK_DELAY(3);
    bool ack = BK_ACK();
    BK_CS(false);
    BK_DELAY(BK3632_CS_DELAY);
    return ack;
}

static void deselect_radio(void) {
    BK_CS(true);
    BK_WAKE(true);
    release_pins();
}

static bool write_packet(const uint8_t *packet, uint8_t size) {
    bool ack = select_radio();
    while (size--) {
        uint8_t data = *packet++;
        for (uint8_t bit = 0x80; bit; bit >>= 1) {
            BK_CLOCK(false);
            BK_DELAY(2);
            BK_DATA((data & bit) != 0);
            BK_CLOCK(true);
            BK_DELAY(2);
        }
    }
    BK_DATA(true);
    deselect_radio();
    return ack;
}

#if defined(BK3632_BT_ACK_MS) && !defined(BK3632_DONGLE_ONLY)
static bool initial_ack;

void bk3632_transport_start(const uint8_t *packet, uint8_t size) {
    initial_ack = write_packet(packet, size);
}

bool bk3632_transport_acked(void) {
    if (initial_ack) return !BK_ACK();
    return BK_ACK() ? true : false;
}
#endif

bool bk3632_transport_write(const uint8_t *packet, uint8_t size) {
    bool ack = write_packet(packet, size);
    for (uint8_t i = 0; i < BK3632_ACK_ATTEMPTS; ++i) {
        // Keep this as a bit test. SDCC 4.6 can compare ACC to itself
        // when comparing an __sbit directly to a saved bool.
        if (ack ? !BK_ACK() : BK_ACK()) return true;
        BK_DELAY(BK3632_ACK_DELAY);
    }
    return false;
}

void bk3632_transport_read(uint8_t *status) {
#ifdef BK_SELECT_READ
    BK_SELECT_READ();
#else
    wait_us(225);
    select_radio();
#endif
    for (uint8_t i = 0; i < 4; i++) {
        uint8_t data = 0;
        for (uint8_t bit = 0; bit < 8; bit++) {
            BK_CLOCK(false);
            BK_DELAY(2);
            data = (data << 1) | (BK_INPUT() ? 1 : 0);
            BK_CLOCK(true);
            BK_DELAY(2);
        }
        status[i] = data;
    }
    deselect_radio();
}
