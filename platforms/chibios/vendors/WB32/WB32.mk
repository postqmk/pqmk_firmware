#
# Westberry WB32 specific support
##############################################################################
ifeq ($(strip $(LOW_POWER_ENABLE)), yes)
    PLATFORM_SRC += $(PLATFORM_PATH)/$(PLATFORM_KEY)/vendors/WB32/low_power.c
    # Stop mode wakes up through EXTI line callbacks.
    OPT_DEFS += -DPAL_USE_CALLBACKS=TRUE
endif
