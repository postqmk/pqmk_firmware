// Copyright 2024 Su (@isuua)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    LPWR_NORMAL = 0,
    LPWR_PRESLEEP,
    LPWR_STOP,
    LPWR_WAKEUP,
} lpwr_state_t;

typedef enum {
    LPWR_WAKEUP_NONE = 0,
    LPWR_WAKEUP_MATRIX,
    LPWR_WAKEUP_UART,
    LPWR_WAKEUP_CABLE,
    LPWR_WAKEUP_USB,
    LPWR_WAKEUP_ONEKEY,
    LPWR_WAKEUP_ENCODER,
    LPWR_WAKEUP_SWITCH,
} lpwr_wakeupcd_t;

lpwr_state_t    lpwr_get_state(void);
void            lpwr_set_state(lpwr_state_t state);
void            lpwr_set_sleep_wakeupcd(lpwr_wakeupcd_t wakeupcd);
lpwr_wakeupcd_t lpwr_get_sleep_wakeupcd(void);
void            lpwr_set_timeout_manual(bool enable);
void            lpwr_task(void);

// Keyboard hooks.
bool lpwr_is_allow_timeout_hook(void);
void lpwr_stop_hook_pre(void);
void lpwr_stop_hook_post(void);
void lpwr_wakeup_hook(void);

// MCU-specific stop mode, implemented in lpwr_<mcu>.c.
void lpwr_exti_init(void);
void lpwr_clock_enable(void);
void mcu_stop_mode(void);
void lpwr_exti_init_hook(void);
void palcallback_cb(uint8_t line);
