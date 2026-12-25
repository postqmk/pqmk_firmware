// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Register the dongle and, unless BK3632_DONGLE_ONLY, Bluetooth (profiles 0..2).
bool bk3632_init(uint8_t profile);
// Serviced by core housekeeping, outside the report callbacks.
void bk3632_task(void);
// Request pairing on the active wireless host. USB and inactive hosts are ignored.
void bk3632_pair(void);
// Cached state of the selected wireless link. Does not initiate a poll.
bool bk3632_is_connected(void);

// Last valid sample from the selected link, or false if unavailable.
bool bk3632_battery_percent(uint8_t *percent);

// Transport contract. Supply these instead of the GPIO implementation with
// BK3632_TRANSPORT = custom. Writes return true only on an ACK transition.
void bk3632_transport_init(void);
bool bk3632_transport_write(const uint8_t *packet, uint8_t size);
void bk3632_transport_read(uint8_t *status);

#if defined(BK3632_BT_ACK_MS) && !defined(BK3632_DONGLE_ONLY)
// One outstanding Bluetooth report. Remember ACK before selecting the radio,
// then sample it without touching CS until the next transfer.
void bk3632_transport_start(const uint8_t *packet, uint8_t size);
bool bk3632_transport_acked(void);
#endif
