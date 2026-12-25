// Copyright 2024 SDK (@sdk66)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

/* Power */
#define LED_POWER_EN_PIN A5  // high: per-key and side LEDs powered
#define LED_BOOST_EN_PIN D2  // high: LED boost converter on (battery)
#define CHARGER_CABLE_PIN A7 // high: USB cable plugged in
#define CHARGER_FULL_PIN A15 // high: battery charged
#define WIN_LOCK_LED_PIN B8  // high: Win key lock indicator on

/* The cable pin tells whether USB has power. The switch's USB position moves the battery to the charger, so the
 * keyboard never runs on USB without a cable; this only keeps its view of USB accurate. */
#define USB_VBUS_PIN CHARGER_CABLE_PIN

/* Connection mode switch: BT = (low, high), 2.4 GHz = (high, low), USB = (high, high) */
#define MODE_SWITCH_BT_PIN C15
#define MODE_SWITCH_2G4_PIN C14

/* Low power: sleep, then stop the MCU, after 5 minutes without input (not while USB is the active host) */
#define LOW_POWER_STOP_TIMEOUT 300000

/* Wireless module */
// Drop off the USB bus in the wireless modes.
#define USB_STOP_WHEN_INACTIVE
#define UART_DRIVER SD3
#define UART_TX_PIN C10
#define UART_RX_PIN C11
#define UART_TX_PAL_MODE 7
#define UART_RX_PAL_MODE 7

#define MD_BT1_NAME "R87Pro"
#define MD_BT2_NAME "R87Pro"
#define MD_BT3_NAME "R87Pro"
#define MD_DONGLE_PRODUCT "R87 Pro (2.4 GHz)"

/* Battery */
#define BATTERY_LOW_PERCENT 15
#define BATTERY_SHUTDOWN_PERCENT 0

/* SPI flash (EEPROM emulation) */
#define SPI_DRIVER SPIDQ
#define SPI_SCK_PIN B3
#define SPI_MOSI_PIN B5
#define SPI_MISO_PIN B4
#define EXTERNAL_FLASH_SPI_SLAVE_SELECT_PIN C12
#define WEAR_LEVELING_LOGICAL_SIZE (WEAR_LEVELING_BACKING_SIZE / 2)

/* WS2812 */
#define WS2812_SPI_DRIVER SPIDM2
#define WS2812_SPI_DIVISOR 32

/* RGB Matrix */
#define RGB_MATRIX_FRAMEBUFFER_EFFECTS
#define RGB_MATRIX_KEYPRESSES
// The side light bar and the battery, connection and other indicators are drawn on the matrix.
#define RGB_MATRIX_INDICATORS_WHEN_DISABLED

/* Side light bar: 28 LEDs mirrored as 14 logical ones, plus 5 battery LEDs */
#define SIDE_LIGHT_LED_COUNT 33
#define RGBLIGHT_DEFAULT_MODE (RGBLIGHT_MODE_RAINBOW_SWIRL + 5)
#define RGBLIGHT_DISABLE_KEYCODES

/* Encoder */
#define ENCODER_MAP_KEY_DELAY 1

/* Settings plus three custom per-key lighting slots (6 x 17 keys, 2 bytes each) */
#define EECONFIG_KB_DATA_SIZE (4 + 3 * 6 * 17 * 2)
#define RGB_MATRIX_SLOT_INDEX_OFFSET 1
#define RGB_MATRIX_SLOT_DATA_OFFSET 4
#define RGB_MATRIX_SLOT_HS
// Preserve the old REC_SL1..REC_TOG bindings in saved keymaps.
#define RGB_MATRIX_SLOT_LEGACY_FIRST QK_KB_3

// SuperLumi uploads wait for Fn (row 5, col 9) and CAL (row 0, col 13) to be pressed together; both blink meanwhile
#define SUPERLUMI_CONFIRM_KEY 0, 13
#define SUPERLUMI_CONFIRM_WITH 5, 9
