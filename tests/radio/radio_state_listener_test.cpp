/// @file
/// @brief RadioDriver's state notification: what makes a driver tell its listener, and that it stays silent otherwise;
///        the Bridle driver over the fake co-processor (restart with other firmware, loader, refused version, a
///        failed handshake, an update).

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "fake_coprocessor.h"
#include "stubs/radio_test_common.h"
#include "testable_radio_bridle.h"

using namespace esphome::home_io_control;
using namespace esphome::home_io_control::bridle;
using Link = RadioBridle::Link;

namespace {

/// Records what the driver's state was at each notification.
class RecordingStateListener : public RadioStateListener {
 public:
  explicit RecordingStateListener(const RadioDriver &radio) : radio_(radio) {}
  void on_radio_state_changed() override {
    calls++;
    failed.push_back(radio_.is_failed());
    firmware.push_back(radio_.firmware_info());
  }
  /// True when every notification showed a state other than the one before it, the first other than the start state.
  [[nodiscard]] bool every_call_changed_something() const {
    bool previous_failed = false;
    RadioFirmwareInfo previous_firmware;
    for (size_t i = 0; i < calls; i++) {
      if (failed[i] == previous_failed && firmware[i] == previous_firmware)
        return false;
      previous_failed = failed[i];
      previous_firmware = firmware[i];
    }
    return true;
  }
  size_t calls{0};
  std::vector<bool> failed;
  std::vector<RadioFirmwareInfo> firmware;

 private:
  const RadioDriver &radio_;
};

}  // namespace

// === The base class ===

TEST(RadioStateListener, ALatchedFailureAndItsRecoveryEachNotifyOnce) {
  MockRadio radio;
  RecordingStateListener listener(radio);
  radio.set_state_listener(&listener);

  radio.latch("BUSY stuck high");
  EXPECT_EQ(listener.calls, 1u);
  EXPECT_TRUE(listener.failed.back());

  radio.unlatch();
  EXPECT_EQ(listener.calls, 2u);
  EXPECT_FALSE(listener.failed.back());
}

TEST(RadioStateListener, ALatchThatChangesNothingStaysSilent) {
  MockRadio radio;
  RecordingStateListener listener(radio);
  radio.set_state_listener(&listener);
  radio.latch("first cause");
  ASSERT_EQ(listener.calls, 1u);

  radio.latch("a later consequence");  // already failed: the first reason sticks, the answer is the same
  radio.unlatch();
  radio.unlatch();  // already clear

  EXPECT_EQ(listener.calls, 2u) << "the latch and its release, nothing else";
}

TEST(RadioStateListener, AChangeOfTheFirmwareInfoNotifiesAndTheSameInfoDoesNot) {
  MockRadio radio;
  RecordingStateListener listener(radio);
  radio.set_state_listener(&listener);
  RadioFirmwareInfo info;
  info.updatable = true;
  std::snprintf(info.version, sizeof(info.version), "1.0");

  radio.set_firmware_info(info);
  radio.set_firmware_info(info);
  EXPECT_EQ(listener.calls, 1u);

  std::snprintf(info.version, sizeof(info.version), "1.1");
  radio.set_firmware_info(info);
  EXPECT_EQ(listener.calls, 2u);
  EXPECT_STREQ(listener.firmware.back().version, "1.1");
}

TEST(RadioStateListener, ADriverWithoutAListenerChangesStateWithoutTrouble) {
  MockRadio radio;
  radio.latch("no one listens");
  EXPECT_TRUE(radio.is_failed());
}

TEST(RadioStateListener, SettingAListenerDoesNotCallIt) {
  MockRadio radio;
  RecordingStateListener listener(radio);
  radio.set_state_listener(&listener);
  EXPECT_EQ(listener.calls, 0u);
}

// === The Bridle driver ===

namespace {

/// A Bridle driver with a listener set before init(), so the handshake's own changes are seen.
struct ListenedCoprocessor {
  esphome::test_clock::ManualClock clock;
  FakeByteStream stream;
  FakeCoprocessor cp;
  FakeResetLine reset;
  TestableRadioBridle radio;
  RecordingStateListener listener{radio};

  static FakeCoprocessor::Config config(int minor = -1) {
    FakeCoprocessor::Config c;
    c.loader_entry = true;
    c.loader_serves_link = true;
    if (minor >= 0)
      c.proto_minor = static_cast<uint8_t>(minor);
    return c;
  }
  explicit ListenedCoprocessor(bool in_loader = false, int minor = -1, bool init_now = true)
      : cp(stream, config(minor)), radio(&stream, io2g4_phy(), &reset, std::nullopt) {
    reset.on_release = [this] { cp.boot(); };
    if (in_loader)
      cp.start_in_loader(false);
    radio.set_state_listener(&listener);
    if (init_now) {
      EXPECT_TRUE(radio.init());
    }
  }
  /// Passes until the driver has taken a reboot of the co-processor and configured it again (the event mask is set
  /// by the configuration).
  void run_until_reconfigured() {
    for (int t = 0; t < 3000 && !(radio.link_state() == Link::RUNNING && cp.event_mask() != 0); t += 5) {
      esphome::test_clock::advance_ms(5);
      RadioRxPacket packet;
      radio.check_for_packet(packet);
    }
  }
};

std::vector<uint8_t> image_for(const char *version) {
  std::vector<uint8_t> file(IMAGE_HEADER_BYTES + 300);
  uint8_t *p = file.data();
  std::memcpy(p, IMAGE_MAGIC, sizeof(IMAGE_MAGIC));
  p[4] = IMAGE_HEADER_VERSION;
  p[5] = PROTO_MAJOR;
  p[6] = PROTO_MINOR;
  p[7] = 300 & 0xFF;
  p[8] = 300 >> 8;
  std::strncpy(reinterpret_cast<char *>(p + 43), "fake-board", IMAGE_STRING_BYTES);
  std::strncpy(reinterpret_cast<char *>(p + 75), version, IMAGE_STRING_BYTES);
  return file;
}

}  // namespace

TEST(RadioStateListenerBridle, TheStartNotifiesAndEveryCallShowsAChange) {
  ListenedCoprocessor coprocessor;
  ASSERT_EQ(coprocessor.radio.link_state(), Link::RUNNING);
  ASSERT_GE(coprocessor.listener.calls, 1u);
  EXPECT_TRUE(coprocessor.listener.every_call_changed_something());
  EXPECT_STREQ(coprocessor.listener.firmware.back().version, "fake-0.0");
  EXPECT_TRUE(coprocessor.listener.firmware.back().updatable);
  EXPECT_FALSE(coprocessor.listener.failed.back());
}

TEST(RadioStateListenerBridle, ARestartWithOtherFirmwareNotifiesTheNewVersion) {
  ListenedCoprocessor coprocessor;
  size_t const before = coprocessor.listener.calls;

  coprocessor.cp.set_advertised_fw_version("fake-9.9");
  coprocessor.cp.reboot(ResetCause::SOFT);
  coprocessor.run_until_reconfigured();

  ASSERT_EQ(coprocessor.radio.link_state(), Link::RUNNING);
  EXPECT_GT(coprocessor.listener.calls, before);
  EXPECT_TRUE(coprocessor.listener.every_call_changed_something());
  EXPECT_STREQ(coprocessor.listener.firmware.back().version, "fake-9.9");
}

TEST(RadioStateListenerBridle, ARestartWithTheSameFirmwareEndsWhereItBeganWithoutAFinalChange) {
  ListenedCoprocessor coprocessor;
  coprocessor.cp.reboot(ResetCause::SOFT);
  coprocessor.run_until_reconfigured();
  ASSERT_EQ(coprocessor.radio.link_state(), Link::RUNNING);

  EXPECT_TRUE(coprocessor.listener.every_call_changed_something());
  EXPECT_STREQ(coprocessor.listener.firmware.back().version, "fake-0.0");
  EXPECT_TRUE(coprocessor.listener.firmware.back().updatable)
      << "the last state the listener saw is the driver's state";
}

TEST(RadioStateListenerBridle, ACoprocessorInItsLoaderNotifiesOnceWithTheFailureAndTheLoaderState) {
  ListenedCoprocessor coprocessor(/*in_loader=*/true);
  ASSERT_EQ(coprocessor.radio.link_state(), Link::LOADER);

  // The failure latch is cleared and set again inside one step (the old reason is replaced): one call, not a flicker.
  ASSERT_EQ(coprocessor.listener.calls, 1u);
  EXPECT_TRUE(coprocessor.listener.failed.back());
  EXPECT_TRUE(coprocessor.listener.firmware.back().in_loader);
  EXPECT_FALSE(coprocessor.listener.firmware.back().firmware_valid);
}

TEST(RadioStateListenerBridle, ARefusedProtocolVersionNotifiesTheRefusal) {
  ListenedCoprocessor coprocessor(/*in_loader=*/false, PROTO_MINOR + 1);

  ASSERT_EQ(coprocessor.listener.calls, 1u) << "the link, the stored firmware and the latch change in one step";
  EXPECT_TRUE(coprocessor.listener.failed.back());
  EXPECT_TRUE(coprocessor.listener.firmware.back().version_refused);
}

TEST(RadioStateListenerBridle, AHandshakeThatNeverGetsAnAnswerLatchesAndNotifiesTheFailure) {
  ListenedCoprocessor coprocessor(false, -1, /*init_now=*/false);
  coprocessor.cp.set_silent(true);

  EXPECT_FALSE(coprocessor.radio.init());

  EXPECT_EQ(coprocessor.listener.calls, 1u);
  EXPECT_TRUE(coprocessor.listener.failed.back());
}

TEST(RadioStateListenerBridle, AnUpdateFromTheLoaderNotifiesTheRecovery) {
  ListenedCoprocessor coprocessor(/*in_loader=*/true);
  size_t const before = coprocessor.listener.calls;
  auto const image = image_for("fake-1.2");

  ASSERT_TRUE(coprocessor.radio.update_firmware(image.data(), image.size()).done());

  EXPECT_GT(coprocessor.listener.calls, before);
  EXPECT_TRUE(coprocessor.listener.every_call_changed_something());
  EXPECT_FALSE(coprocessor.listener.failed.back());
  EXPECT_STREQ(coprocessor.listener.firmware.back().version, "fake-1.2");
  EXPECT_FALSE(coprocessor.listener.firmware.back().in_loader);
}

TEST(RadioStateListenerBridle, AnUpdateThatFailsAfterTheLoaderWasEnteredNotifiesTheLoaderWithoutFirmware) {
  ListenedCoprocessor coprocessor;
  coprocessor.cp.fail_next_hash_check();
  auto const image = image_for("fake-1.2");

  EXPECT_FALSE(coprocessor.radio.update_firmware(image.data(), image.size()).done());

  EXPECT_TRUE(coprocessor.listener.every_call_changed_something());
  EXPECT_TRUE(coprocessor.listener.failed.back());
  EXPECT_TRUE(coprocessor.listener.firmware.back().in_loader);
  EXPECT_FALSE(coprocessor.listener.firmware.back().firmware_valid);
}

TEST(RadioStateListenerBridle, AnUpdateThatBreaksOffInTheTransferNotifiesThatTheStoredFirmwareIsGone) {
  // No `ready` follows a failed chunk: the driver's own note after `fw_begin` is the one that tells the listener.
  ListenedCoprocessor coprocessor(/*in_loader=*/false);
  coprocessor.cp.fail_next_flash_write();
  auto const image = image_for("fake-1.2");

  FirmwareUpdateResult const result = coprocessor.radio.update_firmware(image.data(), image.size());

  ASSERT_EQ(result.status, FirmwareUpdateStatus::TRANSFER_FAILED);
  EXPECT_TRUE(coprocessor.listener.every_call_changed_something());
  EXPECT_TRUE(coprocessor.listener.firmware.back().in_loader);
  EXPECT_FALSE(coprocessor.listener.firmware.back().firmware_valid);
  EXPECT_STREQ(coprocessor.listener.firmware.back().version, "");
}
