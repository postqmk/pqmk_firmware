# SPDX-License-Identifier: GPL-2.0-or-later
ifeq ($(MCS51_CC),sdcc)
    $(error The RK87 PQP keymap requires mcc51)
endif
include keyboards/royal_kludge/rk87/keymaps/wireless/rules.mk
PQP_ENABLE = yes
ifeq ($(strip $(PQP_STATIC_LAYERS)),)
    PQP_EEPROM_SHADOW = yes
    PQP_POWER_ENABLE = yes
endif

# Inlining both protocol tasks into main exhausts the direct RAM allocator.
MCC51_LDFLAGS += --keep-function raw_hid_task --keep-function pqp_task
