// SPDX-License-Identifier: GPL-2.0-or-later
#include <vector>
#include "test_common.hpp"

extern "C" {
#include "bk3632.h"
#include "connection.h"
#include "eeconfig.h"
#include "host.h"
#include "low_power.h"
void advance_time(uint32_t ms);
void bk3632_test_reset_names(void);
}

using testing::NiceMock;
using Frame = std::vector<uint8_t>;
static std::vector<Frame> packets;
static uint8_t            peer, link_state, bars;
static bool               ack, bad_checksum;
static unsigned           async_writes, ack_checks;

extern "C" bool gpio_read_pin(pin_t) { return false; }
extern "C" void bk3632_transport_init(void) {}
extern "C" bool bk3632_transport_write(const uint8_t *packet, uint8_t size) {
    packets.emplace_back(packet, packet + size);
    EXPECT_EQ(packet[0], 0xaa);
    EXPECT_EQ(packet[1], size - 3);
    uint8_t sum = 0;
    for (auto byte : packets.back())
        sum += byte;
    EXPECT_EQ(sum, 0x55);
    return ack;
}

extern "C" void bk3632_transport_start(const uint8_t *packet, uint8_t size) {
    ++async_writes;
    EXPECT_TRUE(packet[2] == 2 || packet[2] == 5);
    bk3632_transport_write(packet, size);
}

extern "C" bool bk3632_transport_acked(void) {
    ++ack_checks;
    return ack;
}

extern "C" void bk3632_transport_read(uint8_t *status) {
    status[0] = 0xbb;
    status[2] = 0xa0 | (bars >> 1);
    status[3] = ((bars & 1) << 7) | (peer << 5) | link_state | 2; // Caps Lock
    status[1] = 0x55 - status[2] - status[3] + bad_checksum;
}

class BK3632 : public TestFixture {
   public:
    static void SetUpTestCase() {
        TestFixture::SetUpTestCase();
        // The connection registry lives for the process, including --gtest_repeat.
        ASSERT_TRUE(connection_host_is_available(CONNECTION_HOST_2P4GHZ));
        ASSERT_TRUE(connection_host_is_available(CONNECTION_HOST_BLUETOOTH));
    }

    void SetUp() override {
        eeconfig_update_kb(0);
        bk3632_test_reset_names();
        packets.clear();
        async_writes = ack_checks = 0;
        ack          = true;
        bad_checksum = false;
        bars         = 10;
        peer         = 0;
        link_state   = 0x18;
        connection_set_profile(CONNECTION_HOST_BLUETOOTH, 0);
    }

    void pump(unsigned cycles = 6) {
        while (cycles--)
            bk3632_task();
    }

    void select(connection_host_t host) {
        connection_set_host_noeeprom(host);
        host_task();
        pump();
    }

    void start_bluetooth() {
        select(CONNECTION_HOST_BLUETOOTH);
        for (int i = 0; i < 3; ++i) {
            advance_time(150);
            pump();
        }
    }

    void poll() {
        advance_time(100);
        pump();
    }

    void resume_dongle() {
        select(CONNECTION_HOST_2P4GHZ);
        poll();
        auto *radio = connection_get_host_driver(CONNECTION_HOST_2P4GHZ);
        radio->low_power(LOW_POWER_STOP);
        pump();
        ASSERT_FALSE(radio->busy());
        packets.clear();
        radio->low_power(LOW_POWER_SLEEP);
        radio->low_power(LOW_POWER_ACTIVE);
    }

    void tap(uint8_t key) {
        report_keyboard_t report = {};
        report.keys[0]           = key;
        host_keyboard_send(&report);
        report = {};
        host_keyboard_send(&report);
    }

    void TearDown() override {
        NiceMock<TestDriver> driver;
        ack = true;
        select(CONNECTION_HOST_USB);
    }
};

TEST_F(BK3632, SelectPairAndLeave) {
    NiceMock<TestDriver> driver;
    connection_set_profile(CONNECTION_HOST_BLUETOOTH, 2);
    EXPECT_FALSE(connection_pair(CONNECTION_HOST_BLUETOOTH));
    pump();
    EXPECT_TRUE(packets.empty());
    select(CONNECTION_HOST_BLUETOOTH);
    ASSERT_EQ(packets.size(), 1u);
    EXPECT_EQ(packets[0][2], 12);
    for (unsigned i = 0; i < 3; i++) {
        advance_time(149);
        pump();
        ASSERT_EQ(packets.size(), 1u + i);
        advance_time(1);
        pump();
        ASSERT_EQ(packets.size(), 2u + i);
    }
    Frame ble = {0xaa, 29, 8, 0, 11, 'S', 'i', 'n', 'k', '8', '7', 'G', ' ', 'B', 'L', 'E'};
    ble.resize(31);
    ble.push_back(0x3d);
    Frame classic = {0xaa, 29, 8, 1, 15, 'S', 'i', 'n', 'k', '8', '7', 'G', ' ', 'C', 'l', 'a', 's', 's', 'i', 'c'};
    classic.resize(31);
    classic.push_back(0x49);
    EXPECT_EQ(packets[1], ble);
    EXPECT_EQ(packets[2], classic);
    EXPECT_EQ(packets.back(), Frame({0xaa, 3, 1, 0, 3, 0xa4}));
    EXPECT_EQ(connection_get_link_state(), CONNECTION_LINK_SEARCHING);
    EXPECT_FALSE(connection_pair(CONNECTION_HOST_2P4GHZ));
    EXPECT_TRUE(connection_pair(CONNECTION_HOST_BLUETOOTH));
    EXPECT_EQ(connection_get_link_state(), CONNECTION_LINK_PAIRING);
    pump();
    EXPECT_EQ(connection_get_link_state(), CONNECTION_LINK_PAIRING);
    ASSERT_EQ(packets.size(), 6u);
    EXPECT_EQ(packets[4][2], 12);
    EXPECT_EQ(packets.back(), Frame({0xaa, 3, 1, 1, 3, 0xa3}));
    select(CONNECTION_HOST_2P4GHZ);
    EXPECT_EQ(packets.back(), Frame({0xaa, 3, 1, 0, 0, 0xa7}));
    select(CONNECTION_HOST_USB);
    EXPECT_EQ(packets.back()[2], 6);
}

TEST_F(BK3632, RebootSkipsSavedNamesAndReprogramsChangedNames) {
    NiceMock<TestDriver> driver;
    start_bluetooth();
    uint32_t saved = eeconfig_read_kb();
    // Existing Sink87G settings must also match the build-time fingerprint.
    ASSERT_EQ(saved, 0xd1303fc9u);
    select(CONNECTION_HOST_USB);
    bk3632_test_reset_names();
    packets.clear();
    select(CONNECTION_HOST_BLUETOOTH);
    ASSERT_EQ(packets.size(), 2u);
    EXPECT_EQ(packets[0][2], 12);
    EXPECT_EQ(packets[1][2], 1);
    select(CONNECTION_HOST_USB);
    eeconfig_update_kb(saved ^ 1);
    bk3632_test_reset_names();
    packets.clear();
    start_bluetooth();
    ASSERT_EQ(packets.size(), 4u);
    EXPECT_EQ(packets[1][2], 8);
    EXPECT_EQ(packets[2][2], 8);
    EXPECT_EQ(eeconfig_read_kb(), saved);
}

TEST_F(BK3632, MissedFirstNameAckRetriesOnlyOnNextBoot) {
    NiceMock<TestDriver> driver;
    select(CONNECTION_HOST_BLUETOOTH);
    ack = false;
    advance_time(150);
    pump();
    ack = true;
    for (int i = 0; i < 2; ++i) {
        advance_time(150);
        pump();
    }
    ASSERT_EQ(packets.size(), 4u);
    EXPECT_EQ(eeconfig_read_kb(), 0u);
    select(CONNECTION_HOST_USB);
    bk3632_test_reset_names();
    packets.clear();
    start_bluetooth();
    ASSERT_EQ(packets.size(), 4u);
    EXPECT_NE(eeconfig_read_kb(), 0u);
}

TEST_F(BK3632, HostChangeCancelsPendingNameAndPairing) {
    NiceMock<TestDriver> driver;
    select(CONNECTION_HOST_BLUETOOTH);
    bk3632_pair();
    pump();
    advance_time(150);
    pump();
    ASSERT_EQ(packets.back()[2], 8);
    EXPECT_EQ(eeconfig_read_kb(), 0u);
    packets.clear();
    select(CONNECTION_HOST_USB);
    advance_time(1000);
    pump();
    ASSERT_EQ(packets.size(), 1u);
    EXPECT_EQ(packets[0][2], 6);
    packets.clear();
    connection_set_profile(CONNECTION_HOST_BLUETOOTH, 1);
    start_bluetooth();
    ASSERT_GE(packets.size(), 3u);
    EXPECT_EQ(packets[0][2], 12);
    EXPECT_EQ(packets[1][2], 8);
    EXPECT_EQ(packets[1][3], 1); // Only the unsent Classic name.
    EXPECT_EQ(packets[2], Frame({0xaa, 3, 1, 0, 2, 0xa5}));
}

TEST_F(BK3632, MissedAckDoesNotRewriteNamesOrRestartPairing) {
    NiceMock<TestDriver> driver;
    select(CONNECTION_HOST_BLUETOOTH);
    ack = false;
    bk3632_pair(); // Keep the original wake and pending name sequence.
    pump();
    for (int i = 0; i < 4; ++i) {
        advance_time(250);
        pump();
    }
    ASSERT_EQ(packets.size(), 6u);
    EXPECT_EQ(packets[1][2], 8);
    EXPECT_EQ(packets[2][2], 8);
    EXPECT_EQ(packets[3][3], 1);
    EXPECT_EQ(packets[4][2], 12);
    EXPECT_EQ(packets[5], Frame({0xaa, 3, 1, 0, 1, 0xa6}));
}

TEST_F(BK3632, ProfileChangePreservesNameDelaysAndCancelsPairing) {
    NiceMock<TestDriver> driver;
    select(CONNECTION_HOST_BLUETOOTH);
    bk3632_pair();
    for (uint8_t i = 0; i < 3; ++i) {
        advance_time(149);
        connection_set_profile(CONNECTION_HOST_BLUETOOTH, (i + 1) % 3);
        pump();
        ASSERT_EQ(packets.size(), 1u + i);
        advance_time(1);
        pump();
    }
    ASSERT_EQ(packets.size(), 4u);
    EXPECT_EQ(packets[1][2], 8);
    EXPECT_EQ(packets[2][2], 8);
    EXPECT_EQ(packets[3], Frame({0xaa, 3, 1, 0, 1, 0xa6}));
}

TEST_F(BK3632, DonglePairingNeverWritesNames) {
    NiceMock<TestDriver> driver;
    select(CONNECTION_HOST_2P4GHZ);
    packets.clear();
    bk3632_pair();
    pump();
    ASSERT_EQ(packets.size(), 2u);
    EXPECT_EQ(packets.back(), Frame({0xaa, 3, 1, 1, 0, 0xa6}));
}

TEST_F(BK3632, OnlyConfirmedPeerReceivesReports) {
    NiceMock<TestDriver> driver;
    start_bluetooth();
    report_keyboard_t report = {};
    report.mods              = 2;
    report.keys[1]           = KC_A;
    poll(); // wrong mode
    host_keyboard_send(&report);
    peer         = 1;
    bad_checksum = true;
    poll();
    host_keyboard_send(&report);
    bad_checksum = false;
    poll();
    EXPECT_EQ(host_keyboard_leds(), 2);
    for (auto &frame : packets) {
        if (frame[2] == 2) EXPECT_EQ(frame[3], 0);
    }
    packets.clear();
    host_keyboard_send(&report);
    report = {};
    host_keyboard_send(&report);
    pump();
    ASSERT_EQ(packets.size(), 2u);
    ASSERT_EQ(packets[0].size(), 32u);
    EXPECT_EQ(packets[0][2], 2);
    EXPECT_EQ(packets[0][3], 2);
    EXPECT_EQ(packets[0][4], KC_A);
    for (int i = 3; i < 31; i++)
        EXPECT_EQ(packets[1][i], 0);
}

TEST_F(BK3632, OnlyConnectedStateAcceptsKeys) {
    NiceMock<TestDriver> driver;
    select(CONNECTION_HOST_2P4GHZ);
    packets.clear();
    report_keyboard_t report = {};
    report.keys[0]           = KC_A;
    for (uint8_t state : {0x00, 0x08, 0x10}) {
        link_state = state;
        poll();
        EXPECT_FALSE(bk3632_is_connected());
        EXPECT_EQ(host_keyboard_leds(), 0);
        host_keyboard_send(&report);
        pump();
    }
    link_state = 0x18;
    poll();
    EXPECT_TRUE(bk3632_is_connected());
    EXPECT_EQ(connection_get_link_state(), CONNECTION_LINK_CONNECTED);
    EXPECT_EQ(host_keyboard_leds(), 2);
    for (const auto &frame : packets) EXPECT_EQ(frame[2], 10);
    packets.clear();
    host_keyboard_send(&report);
    pump();
    ASSERT_EQ(packets.size(), 1u);
    EXPECT_EQ(packets.front()[2], 2);
    EXPECT_EQ(packets.front()[4], KC_A);
}

TEST_F(BK3632, ProfileChangeDropsQueuedKeysAndReleasesOldPeer) {
    NiceMock<TestDriver> driver;
    peer = 1;
    start_bluetooth();
    poll();
    packets.clear();
    report_keyboard_t report = {};
    report.keys[0]           = KC_B;
    host_keyboard_send(&report);
    connection_set_profile(CONNECTION_HOST_BLUETOOTH, 1);
    pump();
    ASSERT_GE(packets.size(), 3u);
    EXPECT_EQ(packets.front()[2], 2);
    EXPECT_EQ(packets.front()[4], 0);
    EXPECT_EQ(packets.back(), Frame({0xaa, 3, 1, 0, 2, 0xa5}));
}

TEST_F(BK3632, MissingAckBacksOffAndUsbCancelsRetry) {
    NiceMock<TestDriver> driver;
    ack = false;
    select(CONNECTION_HOST_2P4GHZ);
    pump(50);
    ASSERT_EQ(packets.size(), 2u);
    advance_time(250);
    pump();
    ASSERT_EQ(packets.size(), 4u);
    select(CONNECTION_HOST_USB);
    packets.clear();
    advance_time(1000);
    pump();
    EXPECT_TRUE(packets.empty());
}

TEST_F(BK3632, ConsumerAndSystemReportsKeepIndependentState) {
    NiceMock<TestDriver> driver;
    select(CONNECTION_HOST_2P4GHZ);
    poll();
    packets.clear();
    host_consumer_send(0x123);
    host_system_send(0x82);
    host_consumer_send(0);
    host_system_send(0);
    pump();
    ASSERT_EQ(packets.size(), 4u);
    ASSERT_EQ(packets[1].size(), 14u);
    EXPECT_EQ(packets[1][2], 5);
    EXPECT_EQ(packets[1][9], 0x23);
    EXPECT_EQ(packets[1][10], 1);
    EXPECT_EQ(packets[1][11], 0x82);
    EXPECT_EQ(packets[2][9], 0);
    EXPECT_EQ(packets[2][11], 0x82);
    EXPECT_EQ(packets[3][11], 0);
}

TEST_F(BK3632, ReconnectClearsKeysAfterLostStatus) {
    NiceMock<TestDriver> driver;
    select(CONNECTION_HOST_2P4GHZ);
    poll();
    report_keyboard_t report = {};
    report.keys[0]           = KC_A;
    host_keyboard_send(&report);
    pump();
    bad_checksum = true;
    poll();
    EXPECT_EQ(host_keyboard_leds(), 0);
    report.keys[0] = KC_B;
    host_keyboard_send(&report);
    packets.clear();
    bad_checksum = false;
    poll();
    ASSERT_GE(packets.size(), 2u);
    EXPECT_EQ(packets[1][2], 2);
    EXPECT_EQ(packets[1][4], 0);
}

TEST_F(BK3632, FullQueueAndMissedAckPreserveRelease) {
    NiceMock<TestDriver> driver;
    select(CONNECTION_HOST_2P4GHZ);
    poll();
    report_keyboard_t report = {};
    for (uint8_t i = 0; i < 40; ++i) {
        report.keys[0] = KC_A + i;
        host_keyboard_send(&report);
    }
    report = {};
    host_keyboard_send(&report);
    ack = false;
    pump(1);
    ack = true;
    advance_time(250);
    pump(48);
    ASSERT_EQ(packets.back().size(), 32u);
    EXPECT_EQ(packets.back()[2], 2);
    EXPECT_EQ(packets.back()[4], 0);
}

TEST_F(BK3632, BatteryUsesOnlyCurrentValidStatus) {
    NiceMock<TestDriver> driver;
    select(CONNECTION_HOST_2P4GHZ);
    uint8_t percent = 0;
    EXPECT_FALSE(bk3632_battery_percent(&percent));
    link_state = 0x10; // The radio reports its battery while searching too.
    for (bars = 0; bars <= 15; ++bars) {
        poll();
        EXPECT_EQ(bk3632_battery_percent(&percent), bars <= 10);
        if (bars <= 10) EXPECT_EQ(percent, bars * 10);
    }
    bars = 1;
    poll();
    EXPECT_TRUE(bk3632_battery_percent(&percent));
    bad_checksum = true;
    poll();
    EXPECT_FALSE(bk3632_battery_percent(&percent));
    bad_checksum = false;
    peer         = 1;
    poll();
    EXPECT_FALSE(bk3632_battery_percent(&percent));
    peer = 0;
    poll();
    EXPECT_TRUE(bk3632_battery_percent(&percent));
    select(CONNECTION_HOST_USB);
    EXPECT_FALSE(bk3632_battery_percent(&percent));
}

TEST_F(BK3632, StandbyDrainsReportsAndReselectsWithoutPairing) {
    NiceMock<TestDriver> driver;
    select(CONNECTION_HOST_2P4GHZ);
    poll();
    auto *radio = connection_get_host_driver(CONNECTION_HOST_2P4GHZ);
    packets.clear();
    radio->low_power(LOW_POWER_SLEEP);
    poll();
    EXPECT_TRUE(packets.empty());
    advance_time(900);
    pump();
    ASSERT_EQ(packets.size(), 1u);
    EXPECT_EQ(packets[0][2], 10);
    packets.clear();
    report_keyboard_t release = {};
    radio->send_keyboard(&release);
    radio->low_power(LOW_POWER_STOP);
    EXPECT_TRUE(radio->busy());
    pump();
    EXPECT_FALSE(radio->busy());
    poll();
    ASSERT_EQ(packets.size(), 2u);
    EXPECT_EQ(packets[0][2], 2);
    EXPECT_EQ(packets[1], Frame({0xaa, 3, 6, 1, 0, 0xa1}));
    radio->low_power(LOW_POWER_SLEEP);
    radio->low_power(LOW_POWER_ACTIVE);
    pump(); // Check immediately after selection.
    ASSERT_EQ(packets.size(), 7u);
    EXPECT_EQ(packets[2][2], 12);
    EXPECT_EQ(packets[3], Frame({0xaa, 3, 1, 0, 0, 0xa7}));
    EXPECT_EQ(packets[4][2], 10);
    EXPECT_EQ(packets[5][2], 2);
    EXPECT_EQ(packets[6][2], 5);
}

TEST_F(BK3632, ReplaysWakeBurstOnlyOnceAfterConfirmation) {
    NiceMock<TestDriver> driver;
    resume_dongle();
    link_state = 0x10;
    tap(KC_A);
    pump();
    ASSERT_EQ(packets.size(), 3u);
    EXPECT_EQ(packets.back()[2], 10);
    packets.clear();
    for (uint8_t key = KC_B; key <= KC_F; ++key) {
        tap(key);
        advance_time(20);
        pump();
    }
    host_consumer_send(0xe9);
    host_consumer_send(0);
    bad_checksum = true;
    link_state   = 0x18;
    advance_time(20);
    pump();
    for (const auto &frame : packets) EXPECT_EQ(frame[2], 10);
    packets.clear();
    bad_checksum = false;
    advance_time(20);
    pump(40);
    ASSERT_EQ(packets.size(), 17u);
    EXPECT_EQ(packets[0][2], 10);
    EXPECT_EQ(packets[1][2], 2);
    EXPECT_EQ(packets[1][4], 0);
    EXPECT_EQ(packets[2][2], 5);
    EXPECT_EQ(packets[2][9], 0);
    for (unsigned i = 0; i < 6; ++i) {
        EXPECT_EQ(packets[3 + 2 * i][4], KC_A + i);
        EXPECT_EQ(packets[4 + 2 * i][4], 0);
    }
    EXPECT_EQ(packets[15][9], 0xe9);
    EXPECT_EQ(packets[16][9], 0);
}

TEST_F(BK3632, WakeRetriesSelectionAndKeepsFinalReleaseOnOverflow) {
    NiceMock<TestDriver> driver;
    resume_dongle();
    ack = false;
    pump();
    ASSERT_EQ(packets.size(), 2u);
    for (unsigned i = 0; i < 20; ++i) tap(KC_A);
    ack = true;
    advance_time(20);
    pump(50);
    ASSERT_EQ(packets.size(), 37u); // Two attempts, one status, 32 reports.
    EXPECT_EQ(packets[2][2], 12);
    EXPECT_EQ(packets[3][2], 1);
    EXPECT_EQ(packets[4][2], 10);
    for (unsigned i = 0; i < 15; ++i) {
        EXPECT_EQ(packets[7 + 2 * i][4], KC_A);
        EXPECT_EQ(packets[8 + 2 * i][4], 0);
    }
}

TEST_F(BK3632, StandbyWhileSearchingDoesNotEnableReplay) {
    NiceMock<TestDriver> driver;
    link_state = 0x10;
    resume_dongle();
    tap(KC_A);
    pump();
    link_state = 0x18;
    poll();
    for (const auto &frame : packets)
        if (frame[2] == 2) EXPECT_EQ(frame[4], 0);
}

TEST_F(BK3632, ExpiredWakeReportsAreDiscarded) {
    NiceMock<TestDriver> driver;
    resume_dongle();
    link_state = 0x10;
    tap(KC_A);
    host_consumer_send(0xe9);
    pump();
    advance_time(2000);
    link_state = 0x18;
    pump();
    host_system_send(0x82);
    host_consumer_send(0);
    host_system_send(0);
    pump();
    for (const auto &frame : packets) {
        if (frame[2] == 2) EXPECT_EQ(frame[4], 0);
        if (frame[2] == 5) EXPECT_EQ(frame[9], 0);
    }
}

TEST_F(BK3632, WakeBurstNeverFollowsPairingOrHostChanges) {
    NiceMock<TestDriver> driver;
    for (int action = 0; action < 4; ++action) {
        resume_dongle();
        tap(KC_B);
        switch (action) {
            case 0: bk3632_pair(); break;
            case 1: select(CONNECTION_HOST_USB); break;
            case 2: peer = 1; break;
            case 3: link_state = 0x08; break;
        }
        pump();
        peer       = 0;
        link_state = 0x18;
        poll();
        for (const auto &frame : packets)
            if (frame[2] == 2) EXPECT_EQ(frame[4], 0);
        select(CONNECTION_HOST_USB);
    }
}

TEST_F(BK3632, DongleKeepsSynchronousBackoff) {
    NiceMock<TestDriver> driver;
    select(CONNECTION_HOST_2P4GHZ);
    poll();
    packets.clear();
    tap(KC_A);
    ack = false;
    pump(1);
    ack = true;
    advance_time(249);
    pump();
    ASSERT_EQ(packets.size(), 1u);
    advance_time(1);
    pump();
    ASSERT_EQ(packets.size(), 4u);
    EXPECT_EQ(packets[1][2], 10);
    EXPECT_EQ(packets[2][4], KC_A);
    EXPECT_EQ(packets[3][4], 0);
    EXPECT_EQ(async_writes, 0u);
}

TEST_F(BK3632, DeferredAckPrecedesDueStatusAndRelease) {
    NiceMock<TestDriver> driver;
    peer = 1;
    start_bluetooth();
    poll();
    advance_time(98);
    packets.clear();
    tap(KC_A);
    ack = false;
    pump(1);
    advance_time(9);
    pump();
    ASSERT_EQ(packets.size(), 1u);
    ack = true;
    pump();
    ASSERT_EQ(packets.size(), 3u);
    EXPECT_EQ(packets[0][4], KC_A);
    EXPECT_EQ(packets[1][2], 10);
    EXPECT_EQ(packets[2][4], 0);
    EXPECT_EQ(async_writes, 2u);
}

TEST_F(BK3632, ThreeQuickRetriesThenBackOff) {
    NiceMock<TestDriver> driver;
    peer = 1;
    start_bluetooth();
    poll();
    packets.clear();
    tap(KC_A);
    ack = false;
    pump();
    for (unsigned i = 1; i <= 4; ++i) {
        advance_time(9);
        pump();
        ASSERT_EQ(packets.size(), i);
        EXPECT_EQ(packets.back()[4], KC_A);
        advance_time(1);
        pump();
    }
    ack = true;
    advance_time(249);
    pump();
    ASSERT_EQ(packets.size(), 4u);
    advance_time(1);
    pump();
    ASSERT_EQ(packets.size(), 7u);
    EXPECT_EQ(packets[4][2], 10);
    EXPECT_EQ(packets[5][4], KC_A);
    EXPECT_EQ(packets[6][4], 0);
}

TEST_F(BK3632, SlotChangeCancelsOutstandingAck) {
    NiceMock<TestDriver> driver;
    peer = 1;
    start_bluetooth();
    poll();
    tap(KC_A);
    ack = false;
    pump(1);
    ASSERT_EQ(ack_checks, 1u);
    packets.clear();
    connection_set_profile(CONNECTION_HOST_BLUETOOTH, 1);
    peer = 2;
    ack  = true;
    pump();
    poll();
    ASSERT_TRUE(bk3632_is_connected());
    EXPECT_EQ(ack_checks, 1u);
    for (const auto &frame : packets)
        if (frame[2] == 2) EXPECT_EQ(frame[4], 0);
}

TEST_F(BK3632, HoldReportsUntilCorruptStatusIsRechecked) {
    NiceMock<TestDriver> driver;
    peer = 1;
    start_bluetooth();
    poll();
    bad_checksum = true;
    packets.clear();
    tap(KC_A);
    poll();
    tap(KC_B);
    bad_checksum = false;
    advance_time(3);
    pump();
    ASSERT_EQ(packets.size(), 1u);
    advance_time(1);
    pump();
    ASSERT_EQ(packets.size(), 6u);
    EXPECT_EQ(packets[1][2], 10);
    EXPECT_EQ(packets[2][4], KC_A);
    EXPECT_EQ(packets[3][4], 0);
    EXPECT_EQ(packets[4][4], KC_B);
    EXPECT_EQ(packets[5][4], 0);
}

TEST_F(BK3632, DiscardOnFailedOrStaleRecheck) {
    NiceMock<TestDriver> driver;
    enum { CORRUPT, WRONG_SLOT, DISCONNECTED, HOST_CHANGE, STALE };
    for (auto reason : {CORRUPT, WRONG_SLOT, DISCONNECTED, HOST_CHANGE, STALE}) {
        SCOPED_TRACE(reason);
        peer = 1;
        start_bluetooth();
        poll();
        ASSERT_TRUE(bk3632_is_connected());
        packets.clear();
        tap(KC_A);
        bad_checksum = true;
        poll();
        bad_checksum = reason == CORRUPT;
        if (reason == WRONG_SLOT) peer = 2;
        if (reason == DISCONNECTED) link_state = 0x10;
        if (reason == HOST_CHANGE) select(CONNECTION_HOST_USB);
        advance_time(reason == STALE ? 26 : 4);
        pump();
        peer         = 1;
        link_state   = 0x18;
        bad_checksum = false;
        poll();
        select(CONNECTION_HOST_USB);
        for (const auto &frame : packets)
            if (frame[2] == 2) EXPECT_EQ(frame[4], 0);
    }
}

TEST_F(BK3632, PendingHeadSurvivesQueueFullOfOtherType) {
    NiceMock<TestDriver> driver;
    peer = 1;
    start_bluetooth();
    poll();
    packets.clear();
    report_keyboard_t report = {};
    report.keys[0]           = KC_A;
    host_keyboard_send(&report);
    ack = false;
    pump(1);
    for (int i = 0; i < 31; ++i)
        host_consumer_send(i % 2 ? 0 : 0xe9);
    report = {};
    host_keyboard_send(&report);
    ack = true;
    pump(41);
    ASSERT_EQ(packets.size(), 32u);
    EXPECT_EQ(packets.front()[4], KC_A);
    EXPECT_EQ(packets[30][2], 2);
    EXPECT_EQ(packets[30][4], 0);
    EXPECT_EQ(packets.back()[2], 5);
    EXPECT_EQ(packets.back()[9], 0xe9);
    host_consumer_send(0);
    pump();
}
