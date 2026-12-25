# SPDX-License-Identifier: GPL-2.0-or-later
CC = sdcc
PLATFORM_RULES = $(PLATFORM_COMMON_DIR)/rules.mk
FIRMWARE_FORMAT = hex
LINK_TARGET = hex
SRC := $(filter-out $(PLATFORM_COMMON_DIR)/%,$(SRC))
PLATFORM_SRC += $(PLATFORM_COMMON_DIR)/platform.c
