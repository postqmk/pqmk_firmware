// SPDX-License-Identifier: GPL-2.0-or-later

#include "test_common.hpp"

using testing::_;

class KeyOverride : public TestFixture {};

TEST_F(KeyOverride, DisableCancelsDeferredTriggerAndForgetsReleasesWhileDisabled) {
    TestDriver driver;
    KeymapKey  ctrl(0, 0, 0, KC_LCTL);
    KeymapKey  b(0, 1, 0, KC_B);
    set_keymap({ctrl, b});

    EXPECT_REPORT(driver, (KC_LCTL)).Times(testing::AnyNumber());
    EXPECT_EMPTY_REPORT(driver).Times(testing::AnyNumber());
    EXPECT_REPORT(driver, (KC_D));
    ctrl.press();
    run_one_scan_loop();
    b.press();
    run_one_scan_loop();
    ctrl.release();
    run_one_scan_loop();
    VERIFY_AND_CLEAR(driver);

    EXPECT_NO_REPORT(driver);
    key_override_off();
    b.release();
    idle_for(600);
    key_override_on();
    VERIFY_AND_CLEAR(driver);

    EXPECT_REPORT(driver, (KC_LCTL));
    EXPECT_EMPTY_REPORT(driver);
    tap_key(ctrl, 600);
}

TEST_F(KeyOverride, ClearDropsActiveReplacementAndDeferredTriggerWithoutChangingEnablement) {
    TestDriver driver;
    KeymapKey  ctrl(0, 0, 0, KC_LCTL);
    KeymapKey  b(0, 1, 0, KC_B);
    set_keymap({ctrl, b});

    // A host handoff must release the replacement on the old host.
    EXPECT_REPORT(driver, (KC_LCTL));
    EXPECT_EMPTY_REPORT(driver);
    EXPECT_REPORT(driver, (KC_D));
    ctrl.press();
    run_one_scan_loop();
    b.press();
    run_one_scan_loop();
    VERIFY_AND_CLEAR(driver);

    EXPECT_EMPTY_REPORT(driver);
    clear_keyboard();
    EXPECT_TRUE(key_override_is_enabled());
    b.release();
    ctrl.release();
    idle_for(600);
    VERIFY_AND_CLEAR(driver);

    // Releasing Ctrl first schedules B. Never replay it on the new host.
    EXPECT_REPORT(driver, (KC_LCTL)).Times(testing::AnyNumber());
    EXPECT_EMPTY_REPORT(driver).Times(testing::AnyNumber());
    EXPECT_REPORT(driver, (KC_D));
    ctrl.press();
    run_one_scan_loop();
    b.press();
    run_one_scan_loop();
    ctrl.release();
    run_one_scan_loop();
    VERIFY_AND_CLEAR(driver);

    EXPECT_NO_REPORT(driver);
    clear_keyboard();
    idle_for(600);
    b.release();
    run_one_scan_loop();
    key_override_off();
    clear_keyboard();
    EXPECT_FALSE(key_override_is_enabled());
    key_override_on();
}

TEST_F(KeyOverride, CallbackCanClearKeyboardWithoutReactivatingReplacement) {
    TestDriver driver;
    KeymapKey  ctrl(0, 0, 0, KC_LCTL);
    KeymapKey  c(0, 1, 0, KC_C);
    set_keymap({ctrl, c});

    EXPECT_REPORT(driver, (KC_LCTL));
    EXPECT_EMPTY_REPORT(driver);
    ctrl.press();
    run_one_scan_loop();
    tap_key(c);
    ctrl.release();
    idle_for(600);
}
