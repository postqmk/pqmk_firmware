// SPDX-License-Identifier: GPL-2.0-or-later
#include "test_common.hpp"

extern "C" {
#include "battery_driver.h"
#include "connection.h"
#include "low_power.h"
void advance_time(uint32_t ms);
void last_matrix_activity_trigger(void);
}

using testing::NiceMock;

static bool     cable;
static uint8_t  gauge;
static unsigned waits;

extern "C" bool gpio_read_pin(pin_t) { return false; }
extern "C" bool usb_vbus_state(void) {
    return cable;
}
extern "C" bool platform_low_power_stop_supported(void) {
    return true;
}
extern "C" void platform_low_power_idle(void) {
    ++waits;
}
extern "C" void battery_driver_init(void) {}
extern "C" uint8_t battery_driver_sample_percent(void) {
    return gauge;
}

class IdlePolicy : public TestFixture {
   public:
    void SetUp() override {
        waits = 0;
        cable = false;
        gauge = BATTERY_PERCENT_UNKNOWN;
        last_matrix_activity_trigger();
    }
    void TearDown() override {
        NiceMock<TestDriver> driver;
        cable = true;
        low_power_wakeup();
        run_one_scan_loop();
        EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    }
};

TEST_F(IdlePolicy, CableAndHeldKeysPreventAutomaticStop) {
    NiceMock<TestDriver> driver;
    auto key = KeymapKey(0, 0, 0, KC_A);
    set_keymap({key});
    gauge = 10;
    cable = true;
    idle_for(450);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    key.press();
    run_one_scan_loop();
    cable = false;
    idle_for(450);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    EXPECT_EQ(waits, 0u);
    key.release();
    run_one_scan_loop();
    idle_for(90);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    advance_time(20);
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_STOP);
}

TEST_F(IdlePolicy, StaleBatteryReadingCannotForceStop) {
    NiceMock<TestDriver> driver;
    gauge = 5;
    battery_init();
    gauge = BATTERY_PERCENT_UNKNOWN;
    idle_for(150);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
    idle_for(60);
    EXPECT_EQ(low_power_get_level(), LOW_POWER_SLEEP);
    housekeeping_task();
    EXPECT_GT(waits, 0u);
    gauge = 20;
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_STOP);
}

TEST_F(IdlePolicy, CableWakesSleepingBoard) {
    NiceMock<TestDriver> driver;
    idle_for(220);
    ASSERT_EQ(low_power_get_level(), LOW_POWER_SLEEP);
    cable = true;
    run_one_scan_loop();
    EXPECT_EQ(low_power_get_level(), LOW_POWER_ACTIVE);
}
