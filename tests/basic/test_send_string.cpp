// SPDX-License-Identifier: GPL-2.0-or-later

#include "test_common.hpp"

extern "C" {
#include "send_string.h"
}

class SendString : public TestFixture {};

TEST_F(SendString, SkipNonAsciiTextButKeepBinaryKeycodes) {
    TestDriver          driver;
    testing::InSequence order;

    EXPECT_REPORT(driver, (KC_A));
    EXPECT_EMPTY_REPORT(driver);
    EXPECT_REPORT(driver, (KC_RSFT));
    EXPECT_EMPTY_REPORT(driver);
    EXPECT_REPORT(driver, (KC_B));
    EXPECT_EMPTY_REPORT(driver);
    send_string("a\xC3\xA9" SS_TAP(X_RSFT) "\x80\xFF" "b");
}
