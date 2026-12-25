# SPDX-License-Identifier: GPL-2.0-or-later
WIRELESS_DRIVER = bk3632

ifneq ($(MCS51_CC),sdcc)
    SCAN_TIME_ENABLE = yes
    MOUSEKEY_ENABLE = yes
    OPT_DEFS += -DMOUSEKEY_SKIP_IDLE
    DYNAMIC_MACRO_ENABLE = yes
endif
ifeq ($(DYNAMIC_MACRO_ENABLE),yes)
    DYNAMIC_MACRO_ASYNC = yes
    OPT_DEFS += -DDYNAMIC_MACRO_COMPACT -DDYNAMIC_MACRO_SIZE=64
endif
BATTERY_ENABLE = yes
BATTERY_DRIVER = bk3632
LOW_POWER_ENABLE = yes
RGB_MATRIX_ENABLE = yes
SRC += rk87_power.c
ifeq ($(RGB_MATRIX_ENABLE),yes)
    RGB_MATRIX_PRECOMPUTE_GEOMETRY = yes
    CONNECTION_INDICATOR_ENABLE = yes
    # Specialize the effect runner to avoid a nine-byte indirect call on mcc51.
    MCC51_LDFLAGS += --inline-function effect_runner_dx_dy_dist
    OPT_DEFS += -DRK87_PWM -DRGB_MATRIX_DISABLE_SHARED_KEYCODES
    SH68F90_PWM_MATRIX = yes
    SRC += rk87_pwm.c
endif
