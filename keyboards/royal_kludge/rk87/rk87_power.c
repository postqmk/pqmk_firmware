// SPDX-License-Identifier: GPL-2.0-or-later
#include "rk87_power.h"
#include "low_power.h"
#include "usb_util.h"

enum { CABLE_PIN = SH68F90_USB_WAKE_PIN, MODE_PIN = 0x55 };

#ifdef RK87_CHARGE_STATUS
#    include "sh68f90/ports.h"
SH68F90_BIT(cable_present, 0xfd);
SH68F90_BIT(charge_full, 0xff);

rk87_charge_t rk87_charger(void) {
    if (!cable_present) return RK87_UNPLUGGED;
    return charge_full ? RK87_FULL : RK87_CHARGING;
}
#endif

#ifdef PQP_POWER_ENABLE
#    include "pqp/power.h"

uint8_t pqp_charge_state(void) {
#    ifdef RK87_CHARGE_STATUS
    switch (rk87_charger()) {
        case RK87_UNPLUGGED: return PQP_CHARGE_DISCONNECTED;
        case RK87_CHARGING: return PQP_CHARGE_CHARGING;
        case RK87_FULL: return PQP_CHARGE_FULL;
    }
    return PQP_POWER_UNKNOWN;
#    else
    return usb_vbus_state() ? PQP_POWER_UNKNOWN : PQP_CHARGE_DISCONNECTED;
#    endif
}
#endif

void rk87_power_init(void) {
    low_power_wake_pin(CABLE_PIN, LOW_POWER_EDGE_RISING, LOW_POWER_WAKE_OFF);
    low_power_wake_pin(MODE_PIN, LOW_POWER_EDGE_BOTH, LOW_POWER_WAKE_OFF);
#ifdef RK87_RADIO_SWITCH
    low_power_wake_pin(0x56, LOW_POWER_EDGE_BOTH, LOW_POWER_WAKE_OFF);
#endif
}
