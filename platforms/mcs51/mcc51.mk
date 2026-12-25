# SPDX-License-Identifier: GPL-2.0-or-later
# mcc51 compiles each unit to LLVM bitcode with Clang, then generates the
# whole program at link time. It uses SDCC's assembler and linker formats.
vpath %.c $(VPATH)
VPATH :=
.DELETE_ON_ERROR:

MCC51_VERSION := $(shell $(CC) --version)
ifeq ($(MCC51_VERSION),)
    $(error Cannot run $(CC). Put mcc51 on PATH, set MCC51 to its path, or select MCS51_CC=sdcc)
endif

MCC51_CPP := $($(INTERMEDIATE_OUTPUT)_DEFS) $(EXTRAFLAGS) \
             $(addprefix -I,$($(INTERMEDIATE_OUTPUT)_INC)) \
             -include $(PLATFORM_COMMON_DIR)/compat.h \
             $(patsubst %,-include %,$($(INTERMEDIATE_OUTPUT)_CONFIG))

OBJ := $(patsubst %.c,$(INTERMEDIATE_OUTPUT)/%.bc,$($(INTERMEDIATE_OUTPUT)_SRC))
MCC51_TOOLS := $(foreach tool,$(CC) sdas8051 sdld,$(shell command -v $(tool)))

MCC51_CONFIG := $(INTERMEDIATE_OUTPUT)/mcc51.txt
.PHONY: mcc51-force
$(MCC51_CONFIG): mcc51-force
	@mkdir -p $(@D)
	@{ echo '$(MCC51_VERSION)' && cksum $(MCC51_TOOLS) && \
	    echo '$(MCC51_CFLAGS) $(MCC51_CPP) $(MCC51_LDFLAGS) $(OBJ)'; } > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@

$(INTERMEDIATE_OUTPUT)/%.bc: %.c $(MCC51_CONFIG) $(PLATFORM_RULES)
	@echo Compiling: $<
	@mkdir -p $(@D)
	@$(CC) -c $(MCC51_CFLAGS) $(MCC51_CPP) -MMD -MP -MF $(@:.bc=.d) -MT $@ $< -o $@

-include $(OBJ:.bc=.d)

# Simulated run counts, so that mcc51 saves flash where time matters least.
# A profile that is out of date costs bytes or speed, never correctness.
ifneq ($(strip $(MCC51_PROFILE)),)
    MCC51_LDFLAGS += --profile $(MCC51_PROFILE)
endif

$(BUILD_DIR)/$(TARGET).hex: $(OBJ) $(MCC51_CONFIG) $(MCC51_PROFILE)
	@echo Linking: $@
	@$(CC) link $(MCC51_LDFLAGS) -o $@ $(filter %.bc,$^)
	@tail -n 6 $(@:.hex=.mem)

hex: $(BUILD_DIR)/$(TARGET).hex
cpfirmware: hex
	@cp $(BUILD_DIR)/$(TARGET).hex .
