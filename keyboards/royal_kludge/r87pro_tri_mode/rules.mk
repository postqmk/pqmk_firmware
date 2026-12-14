RGBLIGHT_DRIVER = custom
RGB_MATRIX_CUSTOM_KB = yes
WIRELESS_DRIVER = linker
LOW_POWER_ENABLE = yes

SRC += \
    side_light.c \
    rgb_record.c

SUPERLUMI_ENABLE = yes
SUPERLUMI_STORAGE = spi_flash
