// SPDX-License-Identifier: GPL-2.0-or-later
#include "pqp/analog.h"
uint16_t pqp_travel(void) {
    return 4000;
}
uint16_t pqp_sample(uint16_t index) {
    return index * 10;
}
bool pqp_thresholds(uint16_t index, uint16_t actuation, uint16_t rapid) {
    return actuation <= 4000 && rapid <= 4000;
}
bool pqp_calibrate(void) {
    return true;
}
