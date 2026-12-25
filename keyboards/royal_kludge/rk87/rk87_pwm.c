// SPDX-License-Identifier: GPL-2.0-or-later
#include "rk87_pwm.h"
#include "battery.h"
#include "connection.h"
#include "low_power.h"
#include "rgb_matrix.h"
#include "sh68f90/power.h"
#include "usb_device_state.h"
#include "usb_util.h"
#ifdef CONFIRMATION_ASYNC_FLUSH
#    include "confirmation/confirmation.h"
#    include "pqp/pqp.h"
#endif

// A short dark phase in a blinking indicator should not repeatedly
// hand the shared matrix pins back and forth between the scanners.
static bool indicator_active;
bool        rk87_battery_held;

void rk87_pwm_set_indicator_active(bool active) {
    indicator_active = active;
}

static bool lighting_allowed(connection_host_t host) {
    if (low_power_get_level() != LOW_POWER_ACTIVE) return false;
    switch (host) {
        case CONNECTION_HOST_USB:
            return sh68f90_usb_active() && usb_device_state_get_configure_state() == USB_DEVICE_STATE_CONFIGURED;
        case CONNECTION_HOST_2P4GHZ:
        case CONNECTION_HOST_BLUETOOTH:
            // Use the cached gauge so a missed status reply cannot flash the LEDs back on.
            return rk87_battery_held || battery_get_percent() > RK87_LOW_BATTERY_PERCENT || usb_vbus_state();
        default:
            return false;
    }
}

bool rk87_pwm_task(void) {
    connection_host_t host = connection_get_host();
    bool allowed = lighting_allowed(host);
    rgb_matrix_set_suspend_state(!allowed);
    bool indicator = indicator_active || rk87_battery_held;
#ifdef RK87_CHARGE_STATUS
    indicator |= rk87_status_active(host == CONNECTION_HOST_USB);
#endif
#ifdef CONFIRMATION_ASYNC_FLUSH
    if (!rgb_matrix_get_val()) indicator |= confirmation_waiting() || pqp_watching();
#endif
    return sh68f90_pwm_task(allowed && (indicator || (rgb_matrix_is_enabled() && rgb_matrix_get_val())));
}
