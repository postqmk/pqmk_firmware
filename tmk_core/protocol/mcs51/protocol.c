// SPDX-License-Identifier: GPL-2.0-or-later
#include "host.h"
#include "timer.h"

// The simulator inspects the last 6KRO report in XRAM.
volatile report_keyboard_t mcs51_report;

static void send_keyboard(report_keyboard_t *report) {
    mcs51_report = *report;
}

static host_driver_t driver = {.send_keyboard = send_keyboard};

void protocol_setup(void) {}
void protocol_pre_init(void) {
    host_set_driver(&driver);
}
void protocol_post_init(void) {}
void protocol_pre_task(void) {
    ++timer_count;
}
void protocol_post_task(void) {}
