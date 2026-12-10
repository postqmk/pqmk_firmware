// Copyright 2026 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

#include <string>

#include "keycode.h"
#include "test_common.hpp"

extern "C" {
#include "connection.h"
#include "low_power.h"
void last_matrix_activity_trigger(void);
}

using testing::_;
using testing::NiceMock;

namespace {

// A 2.4GHz dongle, which can wake its computer.
host_driver_t dongle_driver = {};
int           dongle_wakes  = 0;

void dongle_send_keyboard(report_keyboard_t *report) {}

void dongle_wake_host(void) {
    dongle_wakes++;
}

// Level changes, e.g. "S" entering sleep and "a:m" waking from it by the matrix.
std::string events;

char wake_code(low_power_wake_t reason) {
    switch (reason) {
        case LOW_POWER_WAKE_MATRIX:
            return 'm';
        case LOW_POWER_WAKE_PIN:
            return 'p';
        case LOW_POWER_WAKE_HOST:
            return 'h';
        case LOW_POWER_WAKE_REQUEST:
            return 'r';
        default:
            return '?';
    }
}

} // namespace

extern "C" void low_power_enter_user(low_power_level_t level) {
    events += level == LOW_POWER_SLEEP ? "S" : "?";
}

extern "C" void low_power_exit_user(low_power_level_t level, low_power_wake_t reason) {
    events += "a:";
    events += wake_code(reason);
}

class LowPower : public TestFixture {
   public:
    static void SetUpTestCase() {
        TestFixture::SetUpTestCase();
        dongle_driver.send_keyboard = dongle_send_keyboard;
        dongle_driver.wake_host     = dongle_wake_host;
        connection_register_host(CONNECTION_HOST_2P4GHZ, &dongle_driver);
    }

    void SetUp() override {
        last_matrix_activity_trigger();
        dongle_wakes = 0;
        events.clear();
    }

    void TearDown() override {
        NiceMock<TestDriver> driver;
        connection_host_suspended(CONNECTION_HOST_USB, false);
        connection_host_suspended(CONNECTION_HOST_2P4GHZ, false);
        connection_set_host_noeeprom(CONNECTION_HOST_AUTO);
        low_power_wakeup();
        run_one_scan_loop();
        EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    }
};

TEST_F(LowPower, IdleSleepsOnWirelessHost) {
    NiceMock<TestDriver> driver;
    auto                 key = KeymapKey(0, 0, 0, KC_A);
    set_keymap({key});

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    idle_for(LOW_POWER_SLEEP_TIMEOUT - 10);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);

    idle_for(20);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);
    EXPECT_EQ(events, "S");

    // Any key wakes it.
    key.press();
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "Sa:m");
    EXPECT_EQ(dongle_wakes, 0);

    key.release();
    run_one_scan_loop();
}

TEST_F(LowPower, InputKeepsItAwake) {
    NiceMock<TestDriver> driver;
    auto                 key = KeymapKey(0, 0, 0, KC_A);
    set_keymap({key});

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    idle_for(LOW_POWER_SLEEP_TIMEOUT - 10);
    key.press();
    run_one_scan_loop();
    key.release();
    run_one_scan_loop();

    idle_for(LOW_POWER_SLEEP_TIMEOUT - 10);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "");
}

TEST_F(LowPower, NoIdleSleepOnConnectedUsb) {
    NiceMock<TestDriver> driver;

    idle_for(LOW_POWER_SLEEP_TIMEOUT * 2);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "");
}

TEST_F(LowPower, SuspendedUsbSleeps) {
    NiceMock<TestDriver> driver;

    connection_host_suspended(CONNECTION_HOST_USB, true);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);

    connection_host_suspended(CONNECTION_HOST_USB, false);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "Sa:h");
}

TEST_F(LowPower, KeyWakesSleepingComputer) {
    NiceMock<TestDriver> driver;
    auto                 key = KeymapKey(0, 0, 0, KC_A);
    set_keymap({key});

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    connection_host_suspended(CONNECTION_HOST_2P4GHZ, true);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);

    // The key asks the computer to wake up; the keyboard stays asleep until it does.
    key.press();
    run_one_scan_loop();
    EXPECT_EQ(dongle_wakes, 1);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);

    idle_for(10);
    EXPECT_EQ(dongle_wakes, 1);

    connection_host_suspended(CONNECTION_HOST_2P4GHZ, false);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "Sa:h");

    key.release();
    run_one_scan_loop();
}

TEST_F(LowPower, KeyWakesWhenComputerNeverReportsResuming) {
    NiceMock<TestDriver> driver;
    auto                 key = KeymapKey(0, 0, 0, KC_A);
    set_keymap({key});

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    connection_host_suspended(CONNECTION_HOST_2P4GHZ, true);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);

    key.press();
    run_one_scan_loop();
    key.release();
    run_one_scan_loop();
    int wakes = dongle_wakes;
    EXPECT_GE(wakes, 1);

    // More keys ask again, but don't push the deadline back.
    idle_for(LOW_POWER_WAKE_HOST_TIMEOUT / 2);
    key.press();
    run_one_scan_loop();
    key.release();
    run_one_scan_loop();
    EXPECT_GT(dongle_wakes, wakes);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);

    // The dongle never reports the computer resuming: the keys win.
    idle_for(LOW_POWER_WAKE_HOST_TIMEOUT / 2 + 10);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_FALSE(connection_host_is_suspended(CONNECTION_HOST_2P4GHZ));
    EXPECT_EQ(events, "Sa:m");

    // And it doesn't fall straight back asleep.
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
}

TEST_F(LowPower, InactiveHostSuspendIsIgnored) {
    NiceMock<TestDriver> driver;

    connection_host_suspended(CONNECTION_HOST_2P4GHZ, true);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "");
}

TEST_F(LowPower, HostChangeWakes) {
    NiceMock<TestDriver> driver;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    idle_for(LOW_POWER_SLEEP_TIMEOUT + 10);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);

    connection_set_host_noeeprom(CONNECTION_HOST_USB);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "Sa:h");
}

TEST_F(LowPower, InhibitBlocksAutomaticSleepOnly) {
    NiceMock<TestDriver> driver;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    low_power_inhibit();
    idle_for(LOW_POWER_SLEEP_TIMEOUT + 10);
    connection_host_suspended(CONNECTION_HOST_2P4GHZ, true);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);

    // Requests still go through, e.g. for an empty battery.
    low_power_request(LOW_POWER_SLEEP);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);

    low_power_release();
}

TEST_F(LowPower, ReleaseAllowsSleepAgain) {
    NiceMock<TestDriver> driver;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    low_power_inhibit();
    low_power_inhibit();
    low_power_release();
    idle_for(LOW_POWER_SLEEP_TIMEOUT + 10);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);

    low_power_release();
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);
}

TEST_F(LowPower, UnsupportedLevelsSleep) {
    NiceMock<TestDriver> driver;

    low_power_request(LOW_POWER_OFF);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);
}

TEST_F(LowPower, WakeupRequest) {
    NiceMock<TestDriver> driver;

    low_power_request(LOW_POWER_SLEEP);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);

    low_power_wakeup();
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "Sa:r");
}
