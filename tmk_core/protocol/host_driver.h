/*
Copyright 2011 Jun Wako <wakojun@gmail.com>

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "report.h"
#ifdef MIDI_ENABLE
#    include "midi.h"
#endif

// User-visible radio state is independent of host auto-selection.
typedef enum {
    CONNECTION_LINK_UNKNOWN,
    CONNECTION_LINK_SEARCHING,
    CONNECTION_LINK_PAIRING,
    CONNECTION_LINK_CONNECTED,
} connection_link_state_t;

// Qualify the table type so every pointer uses the same address space.
// Platforms with mutable host drivers leave the qualifier empty.
#ifndef HOST_DRIVER_STORAGE
#    define HOST_DRIVER_STORAGE
#endif

typedef HOST_DRIVER_STORAGE struct {
    uint8_t (*keyboard_leds)(void);
#ifdef NKRO_BOOT_COMPAT_ENABLE
    void (*send_keyboard_nkro)(report_keyboard_nkro_t *);
#else
    void (*send_keyboard)(report_keyboard_t *);
    void (*send_nkro)(report_nkro_t *);
#endif
    void (*send_mouse)(report_mouse_t *);
    void (*send_extra)(report_extra_t *);
#ifdef RAW_ENABLE
    void (*send_raw_hid)(uint8_t *, uint8_t);
#endif

    /* Optional. Reports whether the host is reachable; NULL means always. */
    bool (*is_connected)(void);
    /* Optional. Reports whether NKRO reports can be sent; NULL means the USB report protocol decides. */
    bool (*can_send_nkro)(void);

    /* Optional. Called when the host becomes the active host, e.g. to start a radio. */
    void (*connect)(void);
    /* Optional. Called when the host stops being the active host, after its keys have been released. */
    void (*disconnect)(void);

    /* Optional, for hosts with several pairing slots such as Bluetooth profiles. Profiles are numbered from 0. */
    uint8_t profile_count;
    uint8_t (*get_profile)(void);
    void (*set_profile)(uint8_t profile);
    /* Optional. Forget the pairing of the current profile, e.g. to pair a new device. */
    void (*unpair)(void);

    /* Optional. Wake the host's computer from sleep, e.g. USB remote wakeup. */
    void (*wake_host)(void);
    /* Optional. Reports whether the host still has work in flight, e.g. messages to a module; low power waits for it. */
    bool (*busy)(void);
    /* Optional. Called on the active host when the keyboard's low power level (a low_power_level_t) changes. */
    void (*low_power)(uint8_t level);
#ifdef CONNECTION_ENABLE
    /* Start pairing on the active slot. Separate from deleting a bond. */
    void (*pair)(void);
    // Optional cached status. Must not start a transfer.
    connection_link_state_t (*link_state)(void);
#endif
} host_driver_t;

void send_joystick(report_joystick_t *report);
void send_digitizer(report_digitizer_t *report);
void send_programmable_button(report_programmable_button_t *report);
void send_plover_hid(report_plover_hid_t *report);
