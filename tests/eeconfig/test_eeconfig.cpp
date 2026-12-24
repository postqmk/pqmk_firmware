// SPDX-License-Identifier: GPL-2.0-or-later

#include "test_common.hpp"

extern "C" {
#include "process_quantum.h"
}

class EEConfig : public TestFixture {};

TEST_F(EEConfig, ClearWithoutRebootAppliesDefaultsAndReleasesHeldKeys) {
    TestDriver driver;
    keymap_config.no_gui = true;
    debug_config.matrix  = true;
    eeconfig_update_keymap(&keymap_config);
    eeconfig_update_debug(&debug_config);
    default_layer_set(1 << 1);
    eeconfig_update_default_layer(default_layer_state);
    layer_on(2);

    EXPECT_REPORT(driver, (KC_LSFT));
    register_code(KC_LSFT);
    VERIFY_AND_CLEAR(driver);

    keyrecord_t record   = {};
    record.event.pressed = true;
    EXPECT_EMPTY_REPORT(driver);
    EXPECT_FALSE(process_quantum(QK_CLEAR_EEPROM, &record));
    EXPECT_EQ(get_mods(), 0);
    EXPECT_EQ(layer_state, 0);
    EXPECT_EQ(default_layer_state, 1);
    EXPECT_FALSE(keymap_config.no_gui);
    EXPECT_FALSE(debug_config.matrix);

    keymap_config_t saved;
    eeconfig_read_keymap(&saved);
    EXPECT_EQ(saved.raw, keymap_config.raw);
}

TEST_F(EEConfig, ResetDropsPendingAndLockedOneShotsBeforeSendingRelease) {
    TestDriver driver;
    keymap_config.oneshot_enable = true;
    set_oneshot_layer(2, ONESHOT_OTHER_KEY_PRESSED);
    set_oneshot_locked_mods(MOD_BIT(KC_LSFT));
    EXPECT_REPORT(driver, (KC_LSFT));
    register_code(KC_LSFT);
    VERIFY_AND_CLEAR(driver);
    set_oneshot_mods(MOD_BIT(KC_LCTL));

    EXPECT_EMPTY_REPORT(driver);
    EXPECT_TRUE(eeconfig_reset());
    EXPECT_EQ(get_oneshot_mods(), 0);
    EXPECT_EQ(get_oneshot_locked_mods(), 0);
    EXPECT_FALSE(is_oneshot_layer_active());
    EXPECT_EQ(layer_state, 0);
}
