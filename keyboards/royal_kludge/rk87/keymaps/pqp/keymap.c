// SPDX-License-Identifier: GPL-2.0-or-later
#include "../wireless/keymap.c"

#ifdef PQP_STATIC_LAYERS
_Static_assert(ARRAY_SIZE(keymaps) == PQP_STATIC_LAYERS, "PQP must describe every wireless layer");
#endif

#ifdef PQP_POWER_ENABLE
#    include "pqp/power.h"

bool pqp_host_allowed_kb(connection_host_t host, bool pair) {
    // Match the host shortcuts. Physical switches take precedence at the next edge.
    return true;
}

void pqp_host_selected_kb(connection_host_t host, bool pair) {
    if (pair) connection_pair(connection_get_host());
}
#endif
