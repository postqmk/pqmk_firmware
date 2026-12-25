# SPDX-License-Identifier: GPL-2.0-or-later
# SDCC uses its own preprocessor, assembler, relocatable format and linker.
vpath %.c $(VPATH)
VPATH :=
.DELETE_ON_ERROR:

SDCC_VERSION := $(shell $(CC) --version)
SDCC_FORK := $(findstring /pqmk,$(SDCC_VERSION))
SDCC_NATIVE ?= $(if $(SDCC_FORK),yes,no)
SDCC_POLICY_SUPPORT := $(if $(filter yes,$(SDCC_NATIVE)),$(findstring /pqmk3,$(SDCC_VERSION)))
SDCC_OPT ?= size
ifeq ($(SDCC_OPT),speed)
    SDCC_OPT_FLAG := --opt-code-speed
else ifeq ($(SDCC_OPT),size)
    SDCC_OPT_FLAG := --opt-code-size
else
    $(error SDCC_OPT must be size or speed)
endif

SDCC_FLAGS := $(SDCC_PLATFORM_FLAGS) -mmcs51 --std-c2y --model-large --stack-auto $(SDCC_OPT_FLAG)
# Unused hook arguments, EEPROM offsets cast to pointers, GCC diagnostic pragmas.
SDCC_FLAGS += --disable-warning 85 --disable-warning 88 --disable-warning 115
SDCC_CPP := $($(INTERMEDIATE_OUTPUT)_DEFS) $(EXTRAFLAGS) \
            $(addprefix -I,$($(INTERMEDIATE_OUTPUT)_INC)) \
            --include $(PLATFORM_COMMON_DIR)/compat.h \
            $(patsubst %,--include %,$($(INTERMEDIATE_OUTPUT)_CONFIG))

# build_keyboard.mk attaches the generated headers to each member of OBJ.
OBJ := $(patsubst %.c,$(INTERMEDIATE_OUTPUT)/%.i,$($(INTERMEDIATE_OUTPUT)_SRC))
# Keep unfiltered assembly separate: a caller in another file can make a
# previously discarded function reachable without recompiling its owner.
ifeq ($(SDCC_NATIVE),yes)
    ifeq ($(SDCC_FORK),)
        $(error SDCC_NATIVE=yes requires the PQMK SDCC fork)
    endif
    SDCC_CPP += -DPQMK_NATIVE_SDCC
    SDCC_COMPACT := $(if $(or $(SDCC_POLICY_SUPPORT),$(findstring /pqmk2,$(SDCC_VERSION))),compact)
    # In a local compiler checkout any of these can change between builds.
    SDCC_TOOLS := $(foreach tool,$(CC) sdas8051 sdld,$(shell command -v $(tool)))
else ifneq ($(SDCC_NATIVE),no)
    $(error SDCC_NATIVE must be yes or no)
endif
SDCC_GC ?= yes
ifeq ($(SDCC_GC),yes)
    SDCC_OUTPUT := raw
    # Match the compiler whose assembly and relocated listings we recognize.
    ifneq ($(findstring 4.6.,$(SDCC_VERSION)),)
        SDCC_COMMA := ,
        SDCC_PASSES := $(filter-out no,$(subst $(SDCC_COMMA), ,$(SDCC_ASM_PASSES)))
    endif
else ifeq ($(SDCC_GC),no)
    SDCC_OUTPUT := $(if $(filter yes,$(SDCC_NATIVE)),raw,asm)
else
    $(error SDCC_GC must be yes or no)
endif

SDCC_CONFIG := $(INTERMEDIATE_OUTPUT)/sdcc.txt
.PHONY: sdcc-force
$(SDCC_CONFIG): sdcc-force $(SDCC_TOOLS)
	@mkdir -p $(@D)
	@{ $(CC) --version && $(if $(SDCC_TOOLS),cksum $(SDCC_TOOLS) &&) \
	    echo '$(SDCC_FLAGS) $(SDCC_CPP) $(SDCC_LDFLAGS) $(OBJ)' && \
	    echo '$(SDCC_NATIVE) $(SDCC_GC) $(SDCC_KEEP) $(SDCC_PASSES)'; } > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@

$(INTERMEDIATE_OUTPUT)/%.i: %.c $(SDCC_CONFIG) $(PLATFORM_RULES)
	@mkdir -p $(@D)
	@$(CC) $(SDCC_FLAGS) $(SDCC_CPP) -E -Wp,-MMD,-MP,-MF,$(@:.i=.d),-MT,$@ $< > $@

-include $(OBJ:.i=.d)

# SDCC 4.6 reports an internal stack underflow optimizing union returns here.
$(INTERMEDIATE_OUTPUT)/quantum/action_layer.$(SDCC_OUTPUT): private SDCC_FLAGS += --nogcse
SDCC_KEEP_ARGS := $(addprefix --keep=,$(SDCC_KEEP))
SDCC_PAGE := $(filter page,$(SDCC_PASSES))
SDCC_ASM := $(if $(SDCC_PAGE),wide.asm,asm)

ifeq ($(SDCC_NATIVE),yes)
# The index is produced by the C parser. Changes to a selection only
# invalidate code generation in units losing or regaining a definition.
$(INTERMEDIATE_OUTPUT)/%.idx: $(INTERMEDIATE_OUTPUT)/%.i
	@$(CC) $(SDCC_FLAGS) --c1mode --mcs51-index -o $@ < $<

$(OBJ:.i=.omit) &: $(OBJ:.i=.idx)
	@$(CC) --mcs51-resolve $^

$(INTERMEDIATE_OUTPUT)/%.raw: $(INTERMEDIATE_OUTPUT)/%.i $(INTERMEDIATE_OUTPUT)/%.omit
	@echo Compiling: $(@:$(INTERMEDIATE_OUTPUT)/%.raw=%.c)
	@$(CC) $(SDCC_FLAGS) --c1mode --mcs51-unit $(@:.raw=.omit) -o $@ < $<

$(OBJ:.i=.$(SDCC_ASM)) &: $(OBJ:.i=.raw) $(SDCC_CONFIG)
	@$(CC) --mcs51-optimize $(if $(SDCC_POLICY_SUPPORT),$(SDCC_OPT_FLAG)) $(if $(filter yes,$(SDCC_GC)),--pass=gc) $(addprefix --pass=,$(SDCC_PASSES)) $(SDCC_KEEP_ARGS) $(OBJ:.i=.raw)
else
# A new definition in one file can change which hooks are compiled in another.
$(OBJ:.i=.resolved) &: $(OBJ) $(PLATFORM_COMMON_DIR)/resolve.py
	@python3 $(PLATFORM_COMMON_DIR)/resolve.py $(OBJ)

$(INTERMEDIATE_OUTPUT)/%.$(SDCC_OUTPUT): $(INTERMEDIATE_OUTPUT)/%.resolved $(SDCC_CONFIG) $(PLATFORM_RULES)
	@echo Compiling: $(@:$(INTERMEDIATE_OUTPUT)/%.$(SDCC_OUTPUT)=%.c)
	@$(CC) $(SDCC_FLAGS) --c1mode -o $@ < $<

ifeq ($(SDCC_GC),yes)
SDCC_FILTERS := $(addprefix $(PLATFORM_COMMON_DIR)/,collect_sdcc.py optimize_sdcc.py)
$(OBJ:.i=.$(SDCC_ASM)) &: $(OBJ:.i=.raw) $(SDCC_FILTERS)
	@python3 $(PLATFORM_COMMON_DIR)/optimize_sdcc.py $(addprefix --pass=,$(SDCC_PASSES)) $(SDCC_KEEP_ARGS) $(OBJ:.i=.raw)
endif
endif

ifneq ($(SDCC_PAGE),)
# A preliminary link provides CSEG addresses. Keep its artifacts separate
# so the final .asm, .rel, .rst and .map always describe the same program.
SDCC_WIDE := $(INTERMEDIATE_OUTPUT)/wide.hex
ifeq ($(SDCC_NATIVE),yes)
SDCC_PLAN := $(CC) --mcs51-relax $(SDCC_WIDE:.hex=.map) $(OBJ:.i=.wide.asm)
SDCC_VERIFY = $(SDCC_PLAN) --verify $(@:.hex=.map)
else
SDCC_RELAX := $(PLATFORM_COMMON_DIR)/relax_sdcc.py
SDCC_PLAN := python3 $(SDCC_RELAX) $(SDCC_KEEP_ARGS) $(SDCC_WIDE:.hex=.map) $(OBJ:.i=.wide.asm)
SDCC_VERIFY = $(SDCC_PLAN) --verify
endif
$(SDCC_WIDE): $(OBJ:.i=.wide.rel) $(SDCC_CONFIG)
	@$(CC) $(SDCC_FLAGS) $(SDCC_LDFLAGS) --code-size 65536 -o $@ $(filter %.rel,$^)

$(OBJ:.i=.asm) &: $(SDCC_WIDE) $(SDCC_RELAX) $(SDCC_FILTERS)
	@$(SDCC_PLAN)
endif

$(INTERMEDIATE_OUTPUT)/%.rel: $(INTERMEDIATE_OUTPUT)/%.asm $(SDCC_CONFIG)
	@sdas8051 -plosgffw $@ $<

$(BUILD_DIR)/$(TARGET).hex: $(OBJ:.i=.rel) $(SDCC_CONFIG) $(SDCC_WIDE) $(SDCC_RELAX)
	@echo Linking: $@
	@$(CC) $(SDCC_FLAGS) $(SDCC_LDFLAGS) -o $@ $(filter %.rel,$^)
ifneq ($(SDCC_PAGE),)
	@$(SDCC_VERIFY)
endif
	@tail -n 6 $(@:.hex=.mem)

hex: $(BUILD_DIR)/$(TARGET).hex
cpfirmware: hex
	@cp $(BUILD_DIR)/$(TARGET).hex .
