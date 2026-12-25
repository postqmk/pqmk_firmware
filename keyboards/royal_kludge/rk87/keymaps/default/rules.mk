# SPDX-License-Identifier: GPL-2.0-or-later
# Stock SDCC builds the wireless firmware without PQP.
ifeq ($(MCS51_CC),sdcc)
    include keyboards/royal_kludge/rk87/keymaps/wireless/rules.mk
else
    include keyboards/royal_kludge/rk87/keymaps/pqp/rules.mk
endif
