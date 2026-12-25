// SPDX-License-Identifier: GPL-2.0-or-later
#include "sh68f90/ports.h"
#include "quantum.h"
#include "usb_device_state.h"
#ifdef CONNECTION_ENABLE
#    include "connection.h"
#endif
#ifdef LOW_POWER_ENABLE
#    include "low_power.h"
#endif

#ifdef WIRELESS_DRIVER_BK3632

#    ifdef LOW_POWER_ENABLE
#        include "rk87_power.h"
#    endif

// Both boards select USB on P5.5 high (2101 at 0x6c24, 2149 at 0x6db7).
// Apply a stable position once so Fn overrides last until the next edge.
SH68F90_BIT(mode_usb, 0x8d);
#    ifdef RK87_RADIO_SWITCH
SH68F90_BIT(mode_bt, 0x8e);
#    endif

__attribute__((weak)) void rk87_wireless_on_user(void) {
    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
}

static void mode_switch_task(void) {
    enum { SWITCH_UNKNOWN, SWITCH_USB, SWITCH_DONGLE, SWITCH_BT };
    static uint16_t changed;
    static uint8_t  sample, applied;
    uint8_t         position = mode_usb ? SWITCH_USB : SWITCH_DONGLE;
#    ifdef RK87_RADIO_SWITCH
    if (position != SWITCH_USB && mode_bt) position = SWITCH_BT;
#    endif
    if (position != sample) {
        sample  = position;
        changed = timer_read();
    } else if (position != applied && timer_elapsed(changed) >= 20) {
        applied = position;
        if (position == SWITCH_USB)
            connection_set_host_noeeprom(CONNECTION_HOST_USB);
#    ifdef RK87_RADIO_SWITCH
        else if (position == SWITCH_DONGLE)
            connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
#    endif
        else
            rk87_wireless_on_user();
    }
}

void keyboard_post_init_kb(void) {
    P5CR &= ~0x20;
    P5PCR |= 0x20;
#    ifdef RK87_RADIO_SWITCH
    P5CR &= ~0x40;
    P5PCR |= 0x40;
    P7CR &= ~0xa0;
    P7PCR = (P7PCR & ~0x20) | 0x80;
#    endif
#    ifdef LOW_POWER_ENABLE
    rk87_power_init();
#    endif
    keyboard_post_init_user();
}

#endif

#ifdef RGB_MATRIX_SLOT_ENABLE
#    include "rgb_record.h"
#endif
#ifdef RK87_PWM
#    include "rk87_pwm.h"

bool shutdown_kb(bool jump_to_bootloader) {
    sh68f90_pwm_stop();
    return shutdown_user(jump_to_bootloader);
}
#endif

void housekeeping_task_kb(void) {
#ifdef WIRELESS_DRIVER_BK3632
    mode_switch_task();
#endif
}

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
#ifdef CONNECTION_ENABLE
    active = active || connection_get_host() != CONNECTION_HOST_USB;
#endif
#ifdef LOW_POWER_ENABLE
    active = active && low_power_get_level() == LOW_POWER_ACTIVE;
#endif
#    ifdef RGB_MATRIX_SLOT_ENABLE
    if (active && rgb_record_is_editing()) {
        caps_led = win_led = (timer_read() & 256) != 0;
        return;
    }
#    endif
    caps_led = !(active && caps_locked);
    win_led  = !(active && win_locked);
}

#    ifdef RGB_MATRIX_SLOT_ENABLE
// The GPIO lamps need a refresh even when the host lock bits stay the same.
bool rgb_matrix_indicators_kb(void) {
    if (rgb_record_is_editing()) update_indicators();
    return rgb_matrix_indicators_user();
}

void rgb_record_edit_finished_kb(void) {
    update_indicators();
}
#    endif

void led_update_ports(led_t state) {
    caps_locked = state.caps_lock;
    update_indicators();
}

// Suspend, resume and host changes can leave the HID LED bitmap unchanged.
void notify_usb_device_state_change_kb(struct usb_device_state state) {
    notify_usb_device_state_change_user(state);
    update_indicators();
}

#ifdef CONNECTION_ENABLE
void host_connect_active_driver_kb(connection_host_t host) {
    update_indicators();
}
#endif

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

#if defined(RK87_PWM) && defined(RK87_CHARGE_STATUS)
// Only the lamp depends on the selected host. PQP always reports the charger state.
static bool charge_lamp_active(rk87_charge_t charge, bool usb) {
    return charge == RK87_CHARGING || (charge == RK87_FULL && !usb);
}

// Stock 2149 uses the green and blue channels of two unpopulated
// switches (indices 0x62 and 0x64 in its column-major 21-row table).
bool rk87_status_active(bool usb) {
    led_t leds = host_keyboard_led_state();
    return leds.caps_lock || leds.scroll_lock || win_locked || charge_lamp_active(rk87_charger(), usb);
}

bool rgb_matrix_indicators_kb(void) {
    bool result = rgb_matrix_indicators_user();
    led_t leds = host_keyboard_led_state();
    rk87_charge_t charge = rk87_charger();
    bool battery_led = charge_lamp_active(charge, connection_get_host() == CONNECTION_HOST_USB) && (charge == RK87_FULL || (timer_read() & 512));
    bool win_led = win_locked;
#    ifdef RGB_MATRIX_SLOT_ENABLE
    // Blink both locks while painting, even when the slot is blank.
    if (rgb_record_is_editing()) {
        win_led = (timer_read() & 256) != 0;
        leds.caps_lock = win_led;
    }
#    endif
    sh68f90_pwm_set_pixel(14 * 6 + 1, 0, leds.caps_lock ? 255 : 0, leds.scroll_lock ? 255 : 0);
    sh68f90_pwm_set_pixel(16 * 6 + 1, 0, win_led ? 255 : 0, battery_led ? 255 : 0);
    return result;
}
#endif
