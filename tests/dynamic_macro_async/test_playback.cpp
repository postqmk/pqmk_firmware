// SPDX-License-Identifier: GPL-2.0-or-later
#include "test_common.hpp"

extern "C" void advance_time(uint32_t ms);

class AsyncMacro : public TestFixture {};

TEST_F(AsyncMacro, PlaybackWaitsForReleaseAndSpacesEvents) {
    TestDriver driver;
    auto       a = KeymapKey(0, 0, 0, KC_A);
    auto       b = KeymapKey(0, 1, 0, KC_B);
    set_keymap({a, b});
    keyrecord_t events[2] = {};
    events[0].event.type    = KEY_EVENT;
    events[0].event.pressed = true;
    events[1].event.type    = KEY_EVENT;

    b.press();
    EXPECT_REPORT(driver, (KC_B));
    keyboard_task();
    dynamic_macro_play(events, events + 2, 1);
    housekeeping_task();
    b.release();
    EXPECT_EMPTY_REPORT(driver);
    keyboard_task();
    EXPECT_REPORT(driver, (KC_A));
    housekeeping_task();
    advance_time(11);
    housekeeping_task();
    advance_time(1);
    EXPECT_EMPTY_REPORT(driver);
    housekeeping_task();
}

TEST_F(AsyncMacro, PhysicalPressCancelsPendingPlayback) {
    TestDriver driver;
    auto       b = KeymapKey(0, 1, 0, KC_B);
    set_keymap({b});
    keyrecord_t events[2] = {};
    events[0].event.type    = KEY_EVENT;
    events[0].event.pressed = true;
    events[1].event.type    = KEY_EVENT;
    dynamic_macro_play(events, events + 2, 1);
    b.press();
    EXPECT_REPORT(driver, (KC_B));
    keyboard_task();
    b.release();
    EXPECT_EMPTY_REPORT(driver);
    keyboard_task();
    housekeeping_task();
}
