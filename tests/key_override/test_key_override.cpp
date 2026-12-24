// SPDX-License-Identifier: GPL-2.0-or-later

#include "test_common.hpp"

using testing::_;

class KeyOverride : public TestFixture {};

TEST_F(KeyOverride, ReplacementDoesNotReleasePhysicalModifier) {
    TestDriver driver;
    KeymapKey  ctrl(0, 0, 0, KC_LCTL);
    KeymapKey  a(0, 1, 0, KC_A);
    KeymapKey  s(0, 2, 0, KC_S);
    set_keymap({ctrl, a, s});

    // Ctrl+A -> Shift+Ctrl, both immediately and after a deferred activation.
    for (bool ctrl_first : {true, false}) {
        EXPECT_REPORT(driver, (KC_LCTL)).Times(testing::AnyNumber());
        EXPECT_REPORT(driver, (KC_A)).Times(testing::AnyNumber());
        EXPECT_REPORT(driver, (KC_LSFT)).Times(testing::AnyNumber());
        EXPECT_REPORT(driver, (KC_LCTL, KC_LSFT));
        (ctrl_first ? ctrl : a).press();
        run_one_scan_loop();
        (ctrl_first ? a : ctrl).press();
        idle_for(600);
        VERIFY_AND_CLEAR(driver);

        EXPECT_REPORT(driver, (KC_LCTL));
        a.release();
        run_one_scan_loop();
        EXPECT_EQ(get_mods(), MOD_BIT(KC_LCTL));
        VERIFY_AND_CLEAR(driver);

        EXPECT_REPORT(driver, (KC_LCTL, KC_S));
        EXPECT_REPORT(driver, (KC_LCTL));
        tap_key(s);
        EXPECT_EMPTY_REPORT(driver);
        ctrl.release();
        run_one_scan_loop();
        VERIFY_AND_CLEAR(driver);
    }
}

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

TEST_F(KeyOverride, ClearDropsActiveModifiersAndDeferredTriggerWithoutChangingEnablement) {
    TestDriver driver;
    KeymapKey  ctrl(0, 0, 0, KC_LCTL);
    KeymapKey  a(0, 1, 0, KC_A);
    KeymapKey  b(0, 2, 0, KC_B);
    set_keymap({ctrl, a, b});

    // A host handoff must release the replacement modifiers on the old host.
    EXPECT_REPORT(driver, (KC_LCTL));
    EXPECT_REPORT(driver, (KC_LCTL, KC_LSFT));
    ctrl.press();
    run_one_scan_loop();
    a.press();
    run_one_scan_loop();
    VERIFY_AND_CLEAR(driver);

    EXPECT_EMPTY_REPORT(driver);
    clear_keyboard();
    EXPECT_TRUE(key_override_is_enabled());
    a.release();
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
