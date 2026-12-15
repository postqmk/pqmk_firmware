// Copyright 2023 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdint.h>
#include "host_driver.h"

/**
 * \file
 *
 * \defgroup raw_hid Raw HID API
 * \{
 */

/**
 * \brief Callback, invoked when a raw HID report has been received from the host.
 *
 * \param data A pointer to the received data. Always 32 bytes in length.
 * \param length The length of the buffer. Always 32.
 */
void raw_hid_receive(uint8_t *data, uint8_t length);

/**
 * \brief Called by the transports with each raw HID report received: passes it on to raw_hid_receive().
 *
 * \param from The host driver of the connection it came in on.
 * \param data A pointer to the received data. Always 32 bytes in length.
 * \param length The length of the buffer. Always 32.
 */
void raw_hid_receive_from(host_driver_t *from, uint8_t *data, uint8_t length);

/**
 * \brief With RAW_HID_BOOTLOADER_ENABLE, a report starting with this restarts the keyboard in its bootloader: VIA's
 * id_bootloader_jump, which QMK's VIA no longer implements.
 */
#define RAW_HID_BOOTLOADER_ID 0x0B

#ifndef RAW_HID_BOOTLOADER_DELAY
/**
 * \brief How long the keyboard waits, in milliseconds, between answering that report and restarting: time for the
 * answer to reach the computer, also through a wireless receiver.
 */
#    define RAW_HID_BOOTLOADER_DELAY 200
#endif

/**
 * \brief With RAW_HID_BOOTLOADER_ENABLE, restarts the keyboard in its bootloader once a request for it has been answered.
 */
void raw_hid_bootloader_task(void);

/**
 * \brief Send an HID report.
 *
 * \param data A pointer to the data to send. Must always be 32 bytes in length.
 * \param length The length of the buffer. Must always be 32.
 */
void raw_hid_send(uint8_t *data, uint8_t length);

/** \} */
