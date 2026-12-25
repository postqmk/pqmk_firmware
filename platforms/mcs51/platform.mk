# SPDX-License-Identifier: GPL-2.0-or-later
# Keep the generic simulator on SDCC. SH68F90 boards use mcc51 by default.
MCS51_CC ?= $(if $(filter SH68F90,$(MCU)),mcc51,sdcc)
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
ifeq ($(MCU),SH68F90)
    PROTOCOL = SH68F90
    ifeq ($(SH68F90_PWM_MATRIX),yes)
        OPT_DEFS += -DSH68F90_PWM_MATRIX
        PLATFORM_SRC += $(PLATFORM_COMMON_DIR)/sh68f90/pwm_matrix.c
    endif
    # SDCC can address the stack directly on this target.
    # Standard paged MOVX initialization would write the P3 GPIO latch at 0xa0.
    SDCC_PLATFORM_FLAGS += --no-xinit-opt --fomit-frame-pointer
    SDCC_OPT ?= $(if $(SDCC_POLICY_SUPPORT),speed,size)
    SDCC_ASM_PASSES ?= empty step $(SDCC_COMPACT) tails page
    PLATFORM_SRC += $(PLATFORM_COMMON_DIR)/sh68f90/platform.c
    # Keep clear of the vendor settings region. XRAM allocation starts at 1.
    SDCC_LDFLAGS += --code-size 0xc000 --xram-size 0x0fff
    # Training disables outlining. Only simulator images may extend to the
    # settings journal. Applying a stored profile keeps the normal 48 KiB limit.
    SH68F90_CODE_LIMIT := $(if $(filter --profile-map,$(MCC51_LDFLAGS)),0xce00,0xc000)
    MCC51_LDFLAGS += --code-size $(SH68F90_CODE_LIMIT) --xram-size 0x0fff
    # mcc51 can use DPTR1 for copies and XPAGE for peripheral streams.
    # MCC51_CPU=8051 keeps both off (mcc51 docs/ABI.md, "CPU profiles").
    MCC51_CPU ?= sh68f90
    MCC51_LDFLAGS += -mcpu=$(MCC51_CPU)
else
    PLATFORM_SRC += $(PLATFORM_COMMON_DIR)/platform.c
endif
