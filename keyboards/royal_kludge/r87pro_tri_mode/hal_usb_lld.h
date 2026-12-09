// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include_next <hal_usb_lld.h>

// The D+ pull-up is external, powered through B1 (low: connected). QMK's pin names
// aren't available here.
#define USB_PULLUP_POWER_LINE PAL_LINE(GPIOB, 1U)

#undef usb_lld_connect_bus
#define usb_lld_connect_bus(usbp)                                        \
    do {                                                                 \
        wb32_usb_connect(usbp);                                          \
        palSetLineMode(USB_PULLUP_POWER_LINE, PAL_MODE_OUTPUT_PUSHPULL); \
        palClearLine(USB_PULLUP_POWER_LINE);                             \
    } while (0)

#undef usb_lld_disconnect_bus
#define usb_lld_disconnect_bus(usbp)       \
    do {                                   \
        wb32_usb_disconnect(usbp);         \
        palSetLine(USB_PULLUP_POWER_LINE); \
    } while (0)
