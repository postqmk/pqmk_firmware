// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

void rk87_power_init(void);

#ifdef RK87_CHARGE_STATUS
typedef enum { RK87_UNPLUGGED, RK87_CHARGING, RK87_FULL } rk87_charge_t;
rk87_charge_t rk87_charger(void);
#endif
