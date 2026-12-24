// SPDX-License-Identifier: GPL-2.0-or-later

#include "test_common.hpp"

using testing::_;

class DynamicTappingTerm : public TestFixture {
   protected:
    void TearDown() override {
        g_tapping_term = TAPPING_TERM;
        TestFixture::TearDown();
    }
};

TEST_F(DynamicTappingTerm, DownStopsAtOneAndCanStepBackUp) {
    TestDriver driver;
    KeymapKey  down(0, 0, 0, DT_DOWN);
    KeymapKey  up(0, 1, 0, DT_UP);
    set_keymap({down, up});

    EXPECT_NO_REPORT(driver);
    for (uint16_t start : {4, 5}) {
        g_tapping_term = start;
        tap_key(down);
        EXPECT_EQ(g_tapping_term, 1);
        tap_key(down);
        EXPECT_EQ(g_tapping_term, 1);
        tap_key(up);
        EXPECT_EQ(g_tapping_term, 6);
    }
}

TEST_F(DynamicTappingTerm, UpStopsAtUint16MaxAndCanStepBackDown) {
    TestDriver driver;
    KeymapKey  down(0, 0, 0, DT_DOWN);
    KeymapKey  up(0, 1, 0, DT_UP);
    set_keymap({down, up});

    EXPECT_NO_REPORT(driver);
    g_tapping_term = UINT16_MAX - 2;
    tap_key(up);
    EXPECT_EQ(g_tapping_term, UINT16_MAX);
    tap_key(up);
    EXPECT_EQ(g_tapping_term, UINT16_MAX);
    tap_key(down);
    EXPECT_EQ(g_tapping_term, UINT16_MAX - 5);
}
