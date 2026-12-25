// SPDX-License-Identifier: GPL-2.0-or-later
#include "test_common.hpp"

extern "C" {
void     set_time(uint32_t t);
void     advance_time(uint32_t ms);
uint32_t current_access_counter(void);
}

class ScanTime : public TestFixture {};

TEST_F(ScanTime, SnapshotIsStableUntilNextKeyboardTask) {
    TestDriver driver;
    set_time(0xfffffffdu);
    keyboard_task();
    EXPECT_EQ(1u, current_access_counter());

    advance_time(5);
    EXPECT_EQ(0xfffffffdu, scan_time32());
    EXPECT_EQ(0xfffdu, scan_time());
    EXPECT_EQ(0u, current_access_counter());
    EXPECT_EQ(2u, timer_read32());

    keyboard_task();
    EXPECT_EQ(2u, scan_time32());
    EXPECT_EQ(2u, scan_time());
    EXPECT_EQ(5u, scan_elapsed32(0xfffffffdu));
}
