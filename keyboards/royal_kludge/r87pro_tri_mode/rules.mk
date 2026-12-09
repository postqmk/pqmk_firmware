RGBLIGHT_DRIVER = custom
RGB_MATRIX_CUSTOM_KB = yes
WIRELESS_DRIVER = linker

SRC += \
    side_light.c \
    rgb_record.c \
    power/lowpower.c \
    power/lpwr_wb32.c
