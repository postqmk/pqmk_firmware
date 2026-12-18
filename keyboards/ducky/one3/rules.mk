# SPDX-License-Identifier: GPL-2.0-or-later
BOARD = NUC1261SG4AE
MCU_LDSCRIPT = NUC1261SG4AE

SRC += scan.c lighting.c fmc.c script_storage.c
EEPROM_DRIVER = wear_leveling
WEAR_LEVELING_DRIVER = custom
LTO_ENABLE = yes

# Only models with a verified application-to-loader ID supply a default.
PROGRAM_CMD = $(if $(strip $(NU_ISP_DEVICE)),nu-isp-cli -v $(NU_ISP_DEVICE) flash $(BUILD_DIR)/$(TARGET).bin,echo 'Set NU_ISP_DEVICE to the verified LDROM VID:PID for this board' >&2 && false)
