# SPDX-License-Identifier: GPL-2.0-or-later
BOARD = NUC1261SG4AE
MCU_LDSCRIPT = NUC1261SG4AE

SRC += scan.c
EEPROM_DRIVER = transient
LTO_ENABLE = yes
