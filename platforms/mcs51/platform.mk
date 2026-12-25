# SPDX-License-Identifier: GPL-2.0-or-later
MCS51_CC ?= sdcc
ifeq ($(MCS51_CC),mcc51)
    CC = $(or $(MCC51),mcc51)
    PLATFORM_RULES = $(PLATFORM_COMMON_DIR)/mcc51.mk
else ifeq ($(MCS51_CC),sdcc)
    CC = sdcc
    PLATFORM_RULES = $(PLATFORM_COMMON_DIR)/rules.mk
else
    $(error MCS51_CC must be sdcc or mcc51)
endif
# Both compilers write the same HEX and map. Their separate object caches
# can be older than the other compiler's last link, even when flags match.
MCS51_COMPILER := $(INTERMEDIATE_OUTPUT)/compiler.txt
ifneq ($(file <$(MCS51_COMPILER)),$(MCS51_CC))
.PHONY: $(MCS51_COMPILER)
endif
$(MCS51_COMPILER):
	@mkdir -p $(@D)
	@echo '$(MCS51_CC)' > $@

$(BUILD_DIR)/$(TARGET).hex: $(MCS51_COMPILER)

FIRMWARE_FORMAT = hex
LINK_TARGET = hex
SRC := $(filter-out $(PLATFORM_COMMON_DIR)/%,$(SRC))
# Inline small shared functions called on every foreground pass.
# mcc51 ignores names absent from the current build.
MCC51_INLINE_FUNCTIONS ?= supported_level activity_elapsed last_input_activity_elapsed \
    host_keyboard_leds rgb_matrix_set_suspend_state
MCC51_LDFLAGS += $(addprefix --inline-function ,$(MCC51_INLINE_FUNCTIONS))
PLATFORM_SRC += $(PLATFORM_COMMON_DIR)/platform.c
