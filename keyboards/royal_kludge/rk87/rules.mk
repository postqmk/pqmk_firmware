# SPDX-License-Identifier: GPL-2.0-or-later
CUSTOM_MATRIX = lite
SRC += matrix_lite.c
BK3632_NAMES = $(KEYBOARD_PATH_1)/radio_names.json

# How often each part of the code runs, counted in a simulator. Build with
# MCC51_PROFILE= to leave it out.
MCC51_PROFILE ?= $(KEYBOARD_PATH_1)/mcc51.profile

RK87_TABLES := $(INTERMEDIATE_OUTPUT)/src/rk87_tables.h
$(RK87_TABLES): $(KEYBOARD_PATH_2)/generate_tables.py $(KEYBOARD_PATH_2)/info.json
	@mkdir -p $(@D)
	@python3 $< > $@.tmp && mv $@.tmp $@

$(INTERMEDIATE_OUTPUT)/platforms/mcs51/sh68f90/pwm_matrix.i $(INTERMEDIATE_OUTPUT)/platforms/mcs51/sh68f90/pwm_matrix.bc: $(RK87_TABLES)

# The editor also needs the wireless keymap's RGB Matrix driver.
# Set both branches explicitly. Generated info_rules.mk ignores conditionals.
ifeq ($(MCS51_CC),sdcc)
    RGB_MATRIX_SLOT_ENABLE = no
else
    RGB_MATRIX_SLOT_ENABLE = yes
    # Keep shared geometry and timing helpers out of line for the full set.
    MCC51_LDFLAGS += --keep-function rgb_matrix_indicators_kb
    MCC51_LDFLAGS += --keep-function scale16by8 --keep-function sqrt16
endif

ifeq ($(RGB_MATRIX_SLOT_ENABLE),yes)
    SRC += rk87_slots.c
endif
