// Copyright 2024 Su (@isuua)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#include "quantum.h"
#include "usb_main.h"
#include "linker.h"
#include "lowpower.h"

// Idle time before going to sleep.
#ifndef LPWR_TIMEOUT
#    define LPWR_TIMEOUT 300000 // 5 min
#endif

#ifndef LPWR_PRESLEEP_DELAY
#    define LPWR_PRESLEEP_DELAY 200
#endif

#ifndef LPWR_STOP_DELAY
#    define LPWR_STOP_DELAY 200
#endif

#ifndef LPWR_WAKEUP_DELAY
#    define LPWR_WAKEUP_DELAY 200
#endif

static lpwr_state_t    lpwr_state     = LPWR_NORMAL;
static uint32_t        lpwr_timestamp = 0x00;
static lpwr_wakeupcd_t lpwr_wakeupcd  = LPWR_WAKEUP_NONE;
static bool            manual_timeout = false;
static bool            rgb_enable_bak = false;

void last_matrix_activity_trigger(void);
void matrix_init_pins(void);

lpwr_state_t lpwr_get_state(void) {
    return lpwr_state;
}

void lpwr_set_state(lpwr_state_t state) {
    lpwr_state = state;
}

static void lpwr_update_timestamp(void) {
    lpwr_timestamp = sync_timer_read32();
}

static bool lpwr_delay_elapsed(uint32_t delay) {
    return !delay || (sync_timer_elapsed32(lpwr_timestamp) >= delay);
}

void lpwr_set_sleep_wakeupcd(lpwr_wakeupcd_t wakeupcd) {
    lpwr_wakeupcd = wakeupcd;
}

lpwr_wakeupcd_t lpwr_get_sleep_wakeupcd(void) {
    return lpwr_wakeupcd;
}

// Request sleep at the next opportunity.
void lpwr_set_timeout_manual(bool enable) {
    manual_timeout = enable;
}

// 2.4 GHz dongle reports the host suspending or resuming.
void md_receive_host_cb(bool resume) {
    if (resume) {
        if (lpwr_get_state() != LPWR_NORMAL) {
            lpwr_update_timestamp();
            lpwr_set_state(LPWR_WAKEUP);
        }
    } else if (lpwr_get_state() == LPWR_NORMAL) {
        manual_timeout = true;
    }
}

__attribute__((weak)) bool lpwr_is_allow_timeout_hook(void) {
    return true;
}

static bool lpwr_is_allow_timeout(void) {
    if (!lpwr_is_allow_timeout_hook()) {
        manual_timeout = false;
        return false;
    }

    if (!linker_is_active() && (USB_DRIVER.state == USB_ACTIVE)) {
        manual_timeout = false;
        return false;
    }

    if (manual_timeout || (LPWR_TIMEOUT && (last_input_activity_elapsed() >= LPWR_TIMEOUT))) {
        manual_timeout = false;
        return true;
    }

    return false;
}

static void lpwr_enter_stop(void) {
    chSysLock();
    lpwr_exti_init();
    chSysUnlock();

    chSysDisable();
    mcu_stop_mode();
    lpwr_clock_enable();
    matrix_init_pins();
    chSysEnable();
}

static void lpwr_presleep_cb(void) {
#if defined(RGB_MATRIX_ENABLE)
    rgb_enable_bak = rgb_matrix_is_enabled();
    rgb_matrix_disable_noeeprom();
#elif defined(RGBLIGHT_ENABLE)
    rgb_enable_bak = rgblight_is_enabled();
    rgblight_disable_noeeprom();
#endif
    suspend_power_down();
}

__attribute__((weak)) void lpwr_stop_hook_pre(void) {}
__attribute__((weak)) void lpwr_stop_hook_post(void) {}

static void lpwr_stop_cb(void) {
    lpwr_set_sleep_wakeupcd(LPWR_WAKEUP_NONE);

    lpwr_stop_hook_pre();
    lpwr_enter_stop();

    // UART activity is the module talking, not a reason to wake up.
    if (lpwr_get_sleep_wakeupcd() == LPWR_WAKEUP_UART) {
        lpwr_set_state(LPWR_STOP);
    } else {
        lpwr_set_state(LPWR_WAKEUP);
    }

    lpwr_stop_hook_post();
}

__attribute__((weak)) void lpwr_wakeup_hook(void) {}

static void lpwr_wakeup_cb(void) {
    if (rgb_enable_bak) {
#if defined(RGB_MATRIX_ENABLE)
        rgb_matrix_enable_noeeprom();
#elif defined(RGBLIGHT_ENABLE)
        rgblight_enable_noeeprom();
#endif
    }

    suspend_wakeup_init();
    lpwr_wakeup_hook();

    last_matrix_activity_trigger();
}

void lpwr_task(void) {
    switch (lpwr_get_state()) {
        case LPWR_NORMAL:
            if (lpwr_is_allow_timeout()) {
                lpwr_update_timestamp();
                lpwr_set_state(LPWR_PRESLEEP);
            }
            break;
        case LPWR_PRESLEEP:
            if (lpwr_delay_elapsed(LPWR_PRESLEEP_DELAY)) {
                lpwr_presleep_cb();
                lpwr_update_timestamp();
                lpwr_set_state(LPWR_STOP);
            }
            break;
        case LPWR_STOP:
            if (lpwr_delay_elapsed(LPWR_STOP_DELAY)) {
                lpwr_update_timestamp();
                lpwr_stop_cb();
            }
            break;
        case LPWR_WAKEUP:
            if (lpwr_delay_elapsed(LPWR_WAKEUP_DELAY)) {
                lpwr_wakeup_cb();
                lpwr_update_timestamp();
                lpwr_set_state(LPWR_NORMAL);
            }
            break;
        default:
            break;
    }
}
