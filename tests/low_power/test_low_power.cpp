// Copyright 2026 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

#include <map>
#include <string>
#include <vector>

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

bool        dongle_busy = false;
std::string dongle_levels; // Levels the dongle was told about, e.g. "120" for sleep, stop, sleep, active.

bool dongle_is_busy(void) {
    return dongle_busy;
}

void dongle_low_power(uint8_t level) {
    dongle_levels += (char)('0' + level);
}

// Level changes: "S", "T" and "O" entering sleep, stop and off; "s:m" leaving sleep, woken by the matrix.
std::string events;

char level_code(low_power_level_t level) {
    switch (level) {
        case LOW_POWER_SLEEP:
            return 'S';
        case LOW_POWER_STOP:
            return 'T';
        case LOW_POWER_OFF:
            return 'O';
        default:
            return '?';
    }
}

// A platform that can stop: each stop returns the next scripted pin.
bool               stop_supported = false;
bool               usb_cable      = true; // what usb_vbus_state() says
std::vector<pin_t> armed;                 // Pins armed for the current stop
std::vector<pin_t> last_armed;            // Pins armed for the last stop
std::vector<pin_t> wake_script;
int                stops        = 0;
bool               check_result = true;

const pin_t MATRIX_LINE = 100;
const pin_t PLAIN_PIN   = 200;
const pin_t OFF_PIN     = 201;
const pin_t CHECK_PIN   = 202;
const pin_t RISING_PIN  = 203;

// Pin levels, for polling while asleep.
std::map<pin_t, bool> pin_levels;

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

extern "C" bool usb_vbus_state(void) {
    return usb_cable;
}

extern "C" void low_power_enter_user(low_power_level_t level) {
    events += level_code(level);
}

extern "C" void low_power_exit_user(low_power_level_t level, low_power_wake_t reason) {
    events += (char)(level_code(level) - 'A' + 'a');
    events += ':';
    events += wake_code(reason);
}

extern "C" bool gpio_read_pin(pin_t pin) {
    return pin_levels[pin];
}

extern "C" bool low_power_wake_check_user(pin_t pin) {
    return check_result;
}

extern "C" void low_power_matrix_arm(void) {
    low_power_matrix_wake_line(MATRIX_LINE, LOW_POWER_EDGE_FALLING);
}

extern "C" bool platform_low_power_stop_supported(void) {
    return stop_supported;
}

extern "C" void platform_low_power_arm(pin_t pin, low_power_edge_t edge) {
    armed.push_back(pin);
}

extern "C" pin_t platform_low_power_stop(void) {
    stops++;
    last_armed = armed;
    armed.clear();
    if (wake_script.empty()) {
        return NO_PIN;
    }
    pin_t pin = wake_script.front();
    wake_script.erase(wake_script.begin());
    return pin;
}

class LowPower : public TestFixture {
   public:
    static void SetUpTestCase() {
        TestFixture::SetUpTestCase();
        dongle_driver.send_keyboard = dongle_send_keyboard;
        dongle_driver.wake_host     = dongle_wake_host;
        dongle_driver.busy          = dongle_is_busy;
        dongle_driver.low_power     = dongle_low_power;
        connection_register_host(CONNECTION_HOST_2P4GHZ, &dongle_driver);

        low_power_wake_pin(PLAIN_PIN, LOW_POWER_EDGE_BOTH, 0);
        low_power_wake_pin(OFF_PIN, LOW_POWER_EDGE_BOTH, LOW_POWER_WAKE_OFF);
        low_power_wake_pin(CHECK_PIN, LOW_POWER_EDGE_FALLING, LOW_POWER_WAKE_CHECK);
        low_power_wake_pin(RISING_PIN, LOW_POWER_EDGE_RISING, 0);
    }

    void SetUp() override {
        last_matrix_activity_trigger();
        dongle_wakes = 0;
        events.clear();
        stop_supported = false;
        usb_cable      = true;
        armed.clear();
        last_armed.clear();
        wake_script.clear();
        stops        = 0;
        check_result = true;
        pin_levels.clear();
        dongle_busy = false;
        dongle_levels.clear();
    }

    void TearDown() override {
        NiceMock<TestDriver> driver;
        usb_cable = true;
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
    EXPECT_EQ(events, "Ss:m");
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
    EXPECT_EQ(events, "Ss:h");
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
    EXPECT_EQ(events, "Ss:h");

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
    EXPECT_EQ(events, "Ss:m");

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
    EXPECT_EQ(events, "Ss:h");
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
    EXPECT_EQ(events, "Ss:r");
}

TEST_F(LowPower, IdleStopsAfterStopTimeout) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    idle_for(LOW_POWER_STOP_TIMEOUT - 10);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);
    EXPECT_EQ(stops, 0);

    idle_for(20);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_STOP);
    EXPECT_EQ(events, "ST");
    EXPECT_GT(stops, 0);

    // The matrix and every registered pin wake it.
    EXPECT_EQ(last_armed, (std::vector<pin_t>{MATRIX_LINE, PLAIN_PIN, OFF_PIN, CHECK_PIN, RISING_PIN}));
}

TEST_F(LowPower, KeyWakesFromStop) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    idle_for(LOW_POWER_STOP_TIMEOUT + 10);
    ASSERT_EQ(low_power_get_level(), LOW_POWER_STOP);

    wake_script = {MATRIX_LINE};
    idle_for(LOW_POWER_CHECK_TIME + 2);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "STt:ms:m");
    EXPECT_EQ(low_power_wake_pin_get(), NO_PIN);
}

TEST_F(LowPower, KeyFromStopWakesSleepingComputer) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    connection_host_suspended(CONNECTION_HOST_2P4GHZ, true);
    idle_for(LOW_POWER_STOP_TIMEOUT + 10);
    ASSERT_EQ(low_power_get_level(), LOW_POWER_STOP);

    // Back to sleeping, asking the computer to wake up.
    wake_script = {MATRIX_LINE};
    idle_for(LOW_POWER_CHECK_TIME + 2);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);
    EXPECT_EQ(dongle_wakes, 1);
    EXPECT_EQ(events, "STt:m");

    connection_host_suspended(CONNECTION_HOST_2P4GHZ, false);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "STt:ms:h");
}

TEST_F(LowPower, PinWakesFromStop) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    idle_for(LOW_POWER_STOP_TIMEOUT + 10);
    ASSERT_EQ(low_power_get_level(), LOW_POWER_STOP);

    wake_script = {PLAIN_PIN};
    idle_for(LOW_POWER_CHECK_TIME + 1);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "STt:ps:p");
    EXPECT_EQ(low_power_wake_pin_get(), PLAIN_PIN);
}

TEST_F(LowPower, UnknownWakeStopsAgain) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    low_power_request(LOW_POWER_STOP);
    run_one_scan_loop();
    ASSERT_EQ(low_power_get_level(), LOW_POWER_STOP);

    // After each wake-up it runs for a while, then stops again.
    idle_for(LOW_POWER_CHECK_TIME * 3);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_STOP);
    EXPECT_GE(stops, 3);
    EXPECT_EQ(events, "ST");
}

TEST_F(LowPower, CheckPinCanDecline) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    low_power_request(LOW_POWER_STOP);
    run_one_scan_loop();

    check_result = false;
    wake_script  = {CHECK_PIN};
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_STOP);

    check_result = true;
    wake_script  = {CHECK_PIN};
    idle_for(LOW_POWER_CHECK_TIME + 1);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "STt:ps:p");
}

TEST_F(LowPower, OffOnlyWakesOnOffPins) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    low_power_request(LOW_POWER_OFF);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_OFF);
    EXPECT_EQ(events, "SO");

    // Neither the matrix nor other pins are armed, and they don't wake it.
    wake_script = {MATRIX_LINE, PLAIN_PIN};
    idle_for(LOW_POWER_CHECK_TIME * 2 + 1);
    EXPECT_TRUE(wake_script.empty());
    EXPECT_EQ(last_armed, (std::vector<pin_t>{OFF_PIN}));
    EXPECT_EQ(low_power_get_level(), LOW_POWER_OFF);

    wake_script = {OFF_PIN};
    idle_for(LOW_POWER_CHECK_TIME + 1);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "SOo:ps:p");
}

TEST_F(LowPower, NoStopOnUsb) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    connection_host_suspended(CONNECTION_HOST_USB, true);
    idle_for(LOW_POWER_STOP_TIMEOUT * 2);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);
    EXPECT_EQ(stops, 0);
}

TEST_F(LowPower, StopsOnUsbWithoutCable) {
    // The switch on USB but no cable: the keyboard runs on its battery, so it stops as on a wireless host
    NiceMock<TestDriver> driver;
    stop_supported = true;
    usb_cable      = false;

    connection_set_host_noeeprom(CONNECTION_HOST_USB);
    idle_for(LOW_POWER_STOP_TIMEOUT - 10);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);
    EXPECT_EQ(stops, 0);

    idle_for(20);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_STOP);
    EXPECT_GT(stops, 0);
}

TEST_F(LowPower, RequestStopWhileSleeping) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    low_power_request(LOW_POWER_SLEEP);
    run_one_scan_loop();
    low_power_request(LOW_POWER_STOP);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_STOP);
    EXPECT_EQ(events, "ST");
}

TEST_F(LowPower, WakeupRequestFromStop) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    low_power_request(LOW_POWER_STOP);
    run_one_scan_loop();

    low_power_wakeup();
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "STt:rs:r");
}

TEST_F(LowPower, PinWakesFromSleep) {
    NiceMock<TestDriver> driver;

    low_power_request(LOW_POWER_SLEEP);
    run_one_scan_loop();
    ASSERT_EQ(low_power_get_level(), LOW_POWER_SLEEP);

    pin_levels[PLAIN_PIN] = true;
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "Ss:p");
    EXPECT_EQ(low_power_wake_pin_get(), PLAIN_PIN);
}

TEST_F(LowPower, PinWakesFromSleepOnItsEdgeOnly) {
    NiceMock<TestDriver> driver;
    pin_levels[RISING_PIN] = true;

    low_power_request(LOW_POWER_SLEEP);
    run_one_scan_loop();

    // Falling doesn't wake it, rising does.
    pin_levels[RISING_PIN] = false;
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);

    pin_levels[RISING_PIN] = true;
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(low_power_wake_pin_get(), RISING_PIN);
}

TEST_F(LowPower, CheckPinsArentPolledInSleep) {
    NiceMock<TestDriver> driver;
    pin_levels[CHECK_PIN] = true;

    low_power_request(LOW_POWER_SLEEP);
    run_one_scan_loop();

    pin_levels[CHECK_PIN] = false;
    idle_for(5);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);
}

TEST_F(LowPower, PinStateBeforeSleepDoesntWake) {
    NiceMock<TestDriver> driver;

    // A pin that changed while awake doesn't count once asleep.
    pin_levels[PLAIN_PIN] = true;
    low_power_request(LOW_POWER_SLEEP);
    run_one_scan_loop();
    idle_for(5);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);
}

TEST_F(LowPower, BusyHostDelaysStop) {
    NiceMock<TestDriver> driver;
    stop_supported = true;
    dongle_busy    = true;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    low_power_request(LOW_POWER_STOP);
    idle_for(10);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_STOP);
    EXPECT_EQ(stops, 0);

    dongle_busy = false;
    run_one_scan_loop();
    EXPECT_EQ(stops, 1);
}

TEST_F(LowPower, BusyHostDelaysStopForAWhileOnly) {
    NiceMock<TestDriver> driver;
    stop_supported = true;
    dongle_busy    = true;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    low_power_request(LOW_POWER_STOP);
    idle_for(LOW_POWER_BUSY_TIMEOUT - 5);
    EXPECT_EQ(stops, 0);

    idle_for(10);
    EXPECT_GT(stops, 0);
}

TEST_F(LowPower, KeyWhileHostIsBusyWakes) {
    NiceMock<TestDriver> driver;
    auto                 key = KeymapKey(0, 0, 0, KC_A);
    set_keymap({key});
    stop_supported = true;
    dongle_busy    = true;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    low_power_request(LOW_POWER_STOP);
    idle_for(10);
    ASSERT_EQ(low_power_get_level(), LOW_POWER_STOP);

    // Stopping now would arm the pins with the key down, and a key that is down can't wake the MCU.
    key.press();
    dongle_busy = false;
    idle_for(2);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(stops, 0);

    key.release();
    run_one_scan_loop();
}

TEST_F(LowPower, ReleaseWhileHostIsBusyDoesntWake) {
    NiceMock<TestDriver> driver;
    auto                 key = KeymapKey(0, 0, 0, KC_A);
    set_keymap({key});
    stop_supported = true;
    dongle_busy    = true;

    // Like a key that asks for the stop and is let go of while the host finishes.
    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    key.press();
    idle_for(10);
    low_power_request(LOW_POWER_STOP);
    idle_for(10);
    ASSERT_EQ(low_power_get_level(), LOW_POWER_STOP);

    key.release();
    idle_for(10);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_STOP);
    EXPECT_EQ(stops, 0);

    dongle_busy = false;
    run_one_scan_loop();
    EXPECT_EQ(stops, 1);
}

TEST_F(LowPower, HostIsToldAboutLevels) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    low_power_request(LOW_POWER_STOP);
    run_one_scan_loop();
    EXPECT_EQ(dongle_levels, "12");

    wake_script = {PLAIN_PIN};
    run_one_scan_loop();
    EXPECT_EQ(dongle_levels, "1210");
}

TEST_F(LowPower, HostIsToldAfterSwitchingAway) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    low_power_request(LOW_POWER_STOP);
    run_one_scan_loop();

    // The host it slept on hears it's awake again, e.g. to restore its UART.
    connection_set_host_noeeprom(CONNECTION_HOST_USB);
    run_one_scan_loop();
    EXPECT_EQ(dongle_levels, "1210");
    EXPECT_EQ(events, "STt:hs:h");
}

TEST_F(LowPower, KeyWhileCheckingWakes) {
    NiceMock<TestDriver> driver;
    auto                 key = KeymapKey(0, 0, 0, KC_A);
    set_keymap({key});
    stop_supported = true;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    low_power_request(LOW_POWER_STOP);
    run_one_scan_loop();

    // Something woke the MCU but not the keyboard; a key in the meantime does.
    wake_script  = {CHECK_PIN};
    check_result = false;
    run_one_scan_loop();
    ASSERT_EQ(low_power_get_level(), LOW_POWER_STOP);

    key.press();
    idle_for(2);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "STt:ms:m");

    key.release();
    run_one_scan_loop();
}

TEST_F(LowPower, ComputerResumingWhileStoppedWakes) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    connection_host_suspended(CONNECTION_HOST_2P4GHZ, true);
    idle_for(LOW_POWER_STOP_TIMEOUT + 10);
    ASSERT_EQ(low_power_get_level(), LOW_POWER_STOP);

    // E.g. the module woke the MCU with a message that the computer resumed.
    wake_script  = {CHECK_PIN};
    check_result = false;
    run_one_scan_loop();
    connection_host_suspended(CONNECTION_HOST_2P4GHZ, false);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "STt:hs:h");
}

TEST_F(LowPower, StaysAwakeAfterWakingUp) {
    NiceMock<TestDriver> driver;
    stop_supported = true;

    connection_set_host_noeeprom(CONNECTION_HOST_2P4GHZ);
    idle_for(LOW_POWER_STOP_TIMEOUT + 10);
    ASSERT_EQ(low_power_get_level(), LOW_POWER_STOP);

    // A pin wakes it for a full idle timeout, not just until the next check.
    wake_script = {PLAIN_PIN};
    idle_for(LOW_POWER_CHECK_TIME + 1);
    ASSERT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    idle_for(LOW_POWER_SLEEP_TIMEOUT - 10);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(events, "STt:ps:p");
}
