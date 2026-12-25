// SPDX-License-Identifier: GPL-2.0-or-later
#include "sh68f90/ports.h"
#include "quantum.h"
#include "usb_device_state.h"

static bool win_locked;

#ifdef RK87_GPIO_INDICATORS
// Stock 2101 uses two active-low outputs on the radio's GPIO port.
// Access each latch individually so SPI and the indicators coexist.
SH68F90_BIT(caps_led, 0x86);
SH68F90_BIT(win_led, 0x87);

static bool caps_locked;

void led_init_ports(void) {
    // Preload the inactive levels before enabling the outputs.
    caps_led = 1;
    win_led  = 1;
    P0PCR |= 0xc0;
    P0CR |= 0xc0;
}

static void update_indicators(void) {
    bool active = usb_device_state_get_configure_state() == USB_DEVICE_STATE_CONFIGURED;
    caps_led = !(active && caps_locked);
    win_led  = !(active && win_locked);
}

void led_update_ports(led_t state) {
    caps_locked = state.caps_lock;
    update_indicators();
}

// Suspend, resume and host changes can leave the HID LED bitmap unchanged.
void notify_usb_device_state_change_kb(struct usb_device_state state) {
    notify_usb_device_state_change_user(state);
    update_indicators();
}

#endif

// Like stock, keep Win lock out of the settings journal.
bool process_record_kb(uint16_t keycode, keyrecord_t *record) {
    static bool     reset_armed;
    static uint16_t reset_start;
    // Any intervening key event, including releasing Fn first, cancels.
    if (keycode != QK_CLEAR_EEPROM) reset_armed = false;
    if (!process_record_user(keycode, record)) return false;
    if (keycode == QK_CLEAR_EEPROM) {
        if (record->event.pressed) {
            reset_armed = true;
            reset_start = timer_read();
        } else {
            if (reset_armed && timer_elapsed(reset_start) >= 5000) {
                eeconfig_disable();
                soft_reset_keyboard();
            }
            reset_armed = false;
        }
        return false;
    }
    if (keycode == GU_TOGG) {
        if (record->event.pressed) {
            win_locked = !win_locked;
            clear_keyboard();
#ifdef RK87_GPIO_INDICATORS
            update_indicators();
#endif
        }
        return false;
    }
    return !win_locked || (keycode != KC_LGUI && keycode != KC_RGUI);
}
