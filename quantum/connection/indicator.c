// SPDX-License-Identifier: GPL-2.0-or-later
#include "connection.h"
#include "rgb_matrix.h"
#include "timer.h"

enum { SEARCH_MS = 500, PAIR_MS = 200 };

#ifdef CONNECTION_INDICATOR_TIMEOUT
// Use a small countdown instead of dividing a 32-bit timer on each frame.
// An expired indication stays off until a new connection attempt.
_Static_assert(CONNECTION_INDICATOR_TIMEOUT >= SEARCH_MS && CONNECTION_INDICATOR_TIMEOUT / PAIR_MS <= UINT8_MAX, "Indicator timeout outside countdown range");
static uint8_t  last_led = NO_LED, phases;
static bool     lit;
static uint16_t phase_start, interval;
#endif

void connection_indicator_reset(void) {
#ifdef CONNECTION_INDICATOR_TIMEOUT
    last_led = NO_LED;
#endif
}

bool connection_indicator_render(uint8_t led) {
    connection_host_t       host  = connection_get_host();
    connection_link_state_t state = connection_get_link_state();
    if (led == NO_LED || (host != CONNECTION_HOST_BLUETOOTH && host != CONNECTION_HOST_2P4GHZ) ||
        (state != CONNECTION_LINK_SEARCHING && state != CONNECTION_LINK_PAIRING)) {
        connection_indicator_reset();
        return false;
    }

    uint16_t period = state == CONNECTION_LINK_PAIRING ? PAIR_MS : SEARCH_MS;
#ifdef CONNECTION_INDICATOR_TIMEOUT
    uint16_t now = timer_read();
    if (led != last_led || period != interval) {
        last_led    = led;
        interval    = period;
        phases      = period == PAIR_MS ? CONNECTION_INDICATOR_TIMEOUT / PAIR_MS : CONNECTION_INDICATOR_TIMEOUT / SEARCH_MS;
        phase_start = now;
        lit         = true;
    }
    while (phases && TIMER_DIFF_16(now, phase_start) >= interval) {
        phase_start += interval;
        --phases;
        lit = !lit;
    }
    if (!phases) return false;
#else
    bool lit = (timer_read32() / period) & 1;
#endif
    // Overwrite the underlying effect even during the dark phase.
    uint8_t value = lit ? 255 : 0;
    rgb_matrix_set_color(led, host == CONNECTION_HOST_2P4GHZ ? value : 0, 0, host == CONNECTION_HOST_BLUETOOTH ? value : 0);
    return true;
}
