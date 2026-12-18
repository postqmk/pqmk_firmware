# SPDX-License-Identifier: GPL-2.0-or-later
BOARD = NUC1261SG4AE
MCU_LDSCRIPT = NUC1261SG4AE

SRC += scan.c lighting.c fmc.c script_storage.c
EEPROM_DRIVER = wear_leveling
WEAR_LEVELING_DRIVER = custom
LTO_ENABLE = yes

# Application requests use 3233:5310. Override for the D+L cold-start ID.
NU_ISP_DEVICE ?= 3233:5310
PROGRAM_CMD = nu-isp-cli -v $(NU_ISP_DEVICE) flash $(BUILD_DIR)/$(TARGET).bin
