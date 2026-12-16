/// @file
/// @brief RadioBridle's firmware update over the fake co-processor with a loader: the whole update, the checks
///        before it, and each way it can be cut off (spec §3.3, §8.7).

#include <cstring>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "fake_coprocessor.h"
#include "testable_radio_bridle.h"

using namespace esphome::home_io_control;
using namespace esphome::home_io_control::bridle;
using Link = RadioBridle::Link;

namespace {

/// A Bridle image file: header, then @p body_bytes of application.
std::vector<uint8_t> make_image(const char *board, const char *version, size_t body_bytes,
                                uint8_t proto_major = PROTO_MAJOR, uint8_t proto_minor = PROTO_MINOR) {
  std::vector<uint8_t> file(IMAGE_HEADER_BYTES + body_bytes);
  // Layout of spec §3.3: magic, header version, application protocol, length, SHA-256, board, version, signature.
  uint8_t *p = file.data();
  std::memcpy(p, IMAGE_MAGIC, sizeof(IMAGE_MAGIC));
  p[4] = IMAGE_HEADER_VERSION;
  p[5] = proto_major;
  p[6] = proto_minor;
  for (int i = 0; i < 4; i++)
    p[7 + i] = static_cast<uint8_t>(body_bytes >> (8 * i));  // little-endian
  // 32 bytes of hash at 11 stay 0: the fake loader does not hash.
  std::strncpy(reinterpret_cast<char *>(p + 43), board, IMAGE_STRING_BYTES);
  std::strncpy(reinterpret_cast<char *>(p + 75), version, IMAGE_STRING_BYTES);
  for (size_t i = 0; i < body_bytes; i++)
    file[IMAGE_HEADER_BYTES + i] = static_cast<uint8_t>(i * 7 + 3);
  return file;
}

struct UpdateRig {
  esphome::test_clock::ManualClock clock;
  FakeByteStream stream;
  FakeCoprocessor cp;
  FakeResetLine reset;
  TestableRadioBridle radio;

  static FakeCoprocessor::Config config(bool loader_entry, bool serves_link, int minor = -1) {
    FakeCoprocessor::Config c;
    if (minor >= 0)
      c.proto_minor = static_cast<uint8_t>(minor);
    c.loader_entry = loader_entry;
    c.loader_serves_link = serves_link;
    return c;
  }
  explicit UpdateRig(bool loader_entry = true, bool serves_link = true, bool in_loader = false, int minor = -1)
      : cp(stream, config(loader_entry, serves_link, minor)), radio(&stream, io2g4_phy(), &reset, std::nullopt) {
    reset.on_release = [this] { cp.boot(); };
    if (in_loader)
      cp.start_in_loader(false);
    EXPECT_TRUE(radio.init());
  }
  FirmwareUpdateResult update(const std::vector<uint8_t> &image) {
    return radio.update_firmware(image.data(), image.size());
  }
  static std::vector<uint8_t> body(const std::vector<uint8_t> &image) {
    return {image.begin() + IMAGE_HEADER_BYTES, image.end()};
  }
};

constexpr size_t CHUNKS_3 = 2 * FW_DATA_MAX_BYTES + 17;

}  // namespace

// === What the radio says ===

TEST(RadioBridleUpdate, AnApplicationWithALoaderThatServesTheLinkIsUpdatable) {
  UpdateRig rig;
  RadioFirmwareInfo const info = rig.radio.firmware_info();
  EXPECT_TRUE(info.updatable);
  EXPECT_FALSE(info.in_loader);
  EXPECT_STREQ(info.version, "fake-0.0");
  EXPECT_STREQ(info.board, "fake-board");
}

TEST(RadioBridleUpdate, AnApplicationWithoutALoaderIsNotUpdatable) {
  UpdateRig rig(false, true);
  EXPECT_FALSE(rig.radio.firmware_info().updatable);
}

TEST(RadioBridleUpdate, AnApplicationWhoseLoaderDoesNotServeThisLinkIsNotUpdatable) {
  UpdateRig rig(true, false);
  EXPECT_FALSE(rig.radio.firmware_info().updatable);
}

// === The whole update ===

TEST(RadioBridleUpdate, UpdatesTheCoprocessorAndConfiguresTheRadioAgain) {
  UpdateRig rig;
  auto const image = make_image("fake-board", "fake-1.2", CHUNKS_3);
  FirmwareUpdateResult const result = rig.update(image);
  ASSERT_TRUE(result.done()) << firmware_update_status_name(result.status);
  EXPECT_EQ(result.bytes_sent, CHUNKS_3);
  EXPECT_EQ(result.bytes_total, CHUNKS_3);
  EXPECT_EQ(result.resends, 0u);
  EXPECT_EQ(rig.cp.stored_app(), UpdateRig::body(image));
  EXPECT_EQ(rig.cp.commands_of(MsgType::FW_DATA).size(), 3u);
  EXPECT_TRUE(rig.radio.running());
  EXPECT_STREQ(rig.radio.firmware_info().version, "fake-1.2");
  // The radio is a radio again: the configuration went out and the driver transmits.
  EXPECT_GE(rig.cp.commands_of(MsgType::SET_PARAMS).size(), 4u);
  const uint8_t frame[] = {1, 2, 3, 4, 5};
  RadioTxConfig cfg;
  cfg.freq_hz = 868950000;
  EXPECT_TRUE(rig.radio.send_packet(frame, sizeof(frame), cfg).sent());
}

TEST(RadioBridleUpdate, TheUpdateIsNotTraced) {
  UpdateRig rig;
  rig.radio.set_trace(true);
  size_t const before = rig.radio.trace_lines.size();
  ASSERT_TRUE(rig.update(make_image("fake-board", "fake-1.2", 2 * FW_DATA_MAX_BYTES)).done());
  size_t fw_lines = 0;
  for (size_t i = before; i < rig.radio.trace_lines.size(); i++) {
    if (rig.radio.trace_lines[i].find("fw_data") != std::string::npos)
      fw_lines++;
  }
  EXPECT_EQ(fw_lines, 0u);
}

TEST(RadioBridleUpdate, AnExactMultipleOfTheChunkSizeEndsWithoutAnEmptyChunk) {
  UpdateRig rig;
  ASSERT_TRUE(rig.update(make_image("fake-board", "fake-1.2", 2 * FW_DATA_MAX_BYTES)).done());
  EXPECT_EQ(rig.cp.commands_of(MsgType::FW_DATA).size(), 2u);
}

// === Refused before anything is sent ===

TEST(RadioBridleUpdate, ARadioWithoutAServedLoaderIsNotUpdated) {
  UpdateRig rig(true, false);
  FirmwareUpdateResult const r = rig.update(make_image("fake-board", "fake-1.2", 100));
  EXPECT_EQ(r.status, FirmwareUpdateStatus::NOT_UPDATABLE);
  EXPECT_EQ(rig.cp.commands_of(MsgType::ENTER_LOADER).size(), 0u);
  EXPECT_TRUE(rig.radio.running());
}

TEST(RadioBridleUpdate, AnImageForAnotherBoardIsRefusedBeforeTheLoaderIsEntered) {
  UpdateRig rig;
  FirmwareUpdateResult const r = rig.update(make_image("other-board", "fake-1.2", 100));
  EXPECT_EQ(r.status, FirmwareUpdateStatus::IMAGE_REFUSED);
  EXPECT_EQ(rig.cp.commands_of(MsgType::ENTER_LOADER).size(), 0u);
  EXPECT_TRUE(rig.radio.running());
}

TEST(RadioBridleUpdate, AnImageWhoseFirmwareThisHubWouldRefuseIsRefused) {
  UpdateRig rig;
  FirmwareUpdateResult const r = rig.update(make_image("fake-board", "fake-9.9", 100, PROTO_MAJOR, PROTO_MINOR + 1));
  EXPECT_EQ(r.status, FirmwareUpdateStatus::IMAGE_REFUSED);
  EXPECT_EQ(rig.cp.commands_of(MsgType::ENTER_LOADER).size(), 0u);
}

TEST(RadioBridleUpdate, ATruncatedImageIsRefused) {
  UpdateRig rig;
  auto image = make_image("fake-board", "fake-1.2", 100);
  image.pop_back();
  EXPECT_EQ(rig.update(image).status, FirmwareUpdateStatus::IMAGE_REFUSED);
  EXPECT_EQ(rig.cp.commands_of(MsgType::ENTER_LOADER).size(), 0u);
}

// === Cut off or refused during the update ===

TEST(RadioBridleUpdate, ALostAnswerToFwBeginIsSentAgain) {
  UpdateRig rig;
  auto const image = make_image("fake-board", "fake-1.2", CHUNKS_3);
  rig.cp.drop_next_ack_of(MsgType::FW_BEGIN);
  FirmwareUpdateResult const r = rig.update(image);
  ASSERT_TRUE(r.done()) << firmware_update_status_name(r.status);
  EXPECT_EQ(r.resends, 1u);
  EXPECT_EQ(rig.cp.commands_of(MsgType::FW_BEGIN).size(), 2u);
  EXPECT_EQ(rig.cp.stored_app(), UpdateRig::body(image));
}

TEST(RadioBridleUpdate, ALostChunkAnswerCountsAsAResendAndStoresOnce) {
  UpdateRig rig;
  auto const image = make_image("fake-board", "fake-1.2", CHUNKS_3);
  rig.cp.drop_next_ack_of(MsgType::FW_DATA);
  FirmwareUpdateResult const r = rig.update(image);
  ASSERT_TRUE(r.done()) << firmware_update_status_name(r.status);
  EXPECT_EQ(r.resends, 1u);
  EXPECT_EQ(rig.cp.stored_app(), UpdateRig::body(image));
  EXPECT_EQ(rig.cp.fw_data_received(), 4u) << "three chunks and one repeat";
}

TEST(RadioBridleUpdate, ABadHashLeavesTheCoprocessorInItsLoaderWithoutAFirmware) {
  UpdateRig rig;
  rig.cp.fail_next_hash_check();
  FirmwareUpdateResult const r = rig.update(make_image("fake-board", "fake-1.2", 300));
  EXPECT_EQ(r.status, FirmwareUpdateStatus::VERIFY_FAILED);
  EXPECT_FALSE(rig.cp.app_valid());
  EXPECT_TRUE(rig.cp.in_loader());
  EXPECT_FALSE(rig.radio.running());
  RadioFirmwareInfo const info = rig.radio.firmware_info();
  EXPECT_TRUE(info.updatable);
  EXPECT_TRUE(info.in_loader);
  EXPECT_FALSE(info.firmware_valid);
}

TEST(RadioBridleUpdate, AnUpdateStartedAgainFromTheLoaderSucceeds) {
  UpdateRig rig;
  rig.cp.fail_next_hash_check();
  auto const image = make_image("fake-board", "fake-1.2", 300);
  ASSERT_EQ(rig.update(image).status, FirmwareUpdateStatus::VERIFY_FAILED);
  size_t const enters = rig.cp.commands_of(MsgType::ENTER_LOADER).size();
  FirmwareUpdateResult const r = rig.update(image);
  ASSERT_TRUE(r.done()) << firmware_update_status_name(r.status);
  EXPECT_EQ(rig.cp.commands_of(MsgType::ENTER_LOADER).size(), enters) << "already in the loader: no enter_loader";
  EXPECT_TRUE(rig.radio.running());
}

TEST(RadioBridleUpdate, AFlashFailureEndsTheTransferAndTheLoaderStaysUp) {
  UpdateRig rig;
  rig.cp.fail_next_flash_write();
  FirmwareUpdateResult const r = rig.update(make_image("fake-board", "fake-1.2", CHUNKS_3));
  EXPECT_EQ(r.status, FirmwareUpdateStatus::TRANSFER_FAILED);
  EXPECT_TRUE(rig.cp.in_loader());
  EXPECT_EQ(r.bytes_sent, 0u);
}

TEST(RadioBridleUpdate, ARestartOfTheCoprocessorMidTransferEndsTheUpdateAndItIsStartedAgainFromTheLoader) {
  UpdateRig rig;
  auto const image = make_image("fake-board", "fake-1.2", CHUNKS_3);
  size_t chunks = 0;
  rig.cp.set_command_hook([&](MsgType type) {
    if (type == MsgType::FW_DATA && ++chunks == 2)
      rig.cp.reboot(ResetCause::POWER_ON);  // power lost before the second chunk is answered
  });
  FirmwareUpdateResult const r = rig.update(image);
  EXPECT_EQ(r.status, FirmwareUpdateStatus::TRANSFER_FAILED);
  EXPECT_TRUE(rig.cp.in_loader());
  EXPECT_FALSE(rig.cp.app_valid());
  rig.cp.set_command_hook(nullptr);
  FirmwareUpdateResult const again = rig.update(image);
  ASSERT_TRUE(again.done()) << firmware_update_status_name(again.status);
  EXPECT_EQ(rig.cp.stored_app(), UpdateRig::body(image));
}

TEST(RadioBridleUpdate, ALostBootReadyOfTheNewFirmwareIsFoundWithHello) {
  UpdateRig rig;
  rig.cp.lose_boot_ready_after_fw_end();
  FirmwareUpdateResult const r = rig.update(make_image("fake-board", "fake-1.2", 300));
  ASSERT_TRUE(r.done()) << firmware_update_status_name(r.status);
  EXPECT_TRUE(rig.radio.running());
  EXPECT_STREQ(rig.radio.firmware_info().version, "fake-1.2");
  EXPECT_GE(rig.cp.commands_of(MsgType::HELLO).size(), 1u);
}

TEST(RadioBridleUpdate, ALostBootReadyOfTheLoaderIsFoundWithHelloAndTheUpdateGoesOnToTheEnd) {
  UpdateRig rig;
  rig.cp.lose_boot_ready_after_enter_loader();
  auto const image = make_image("fake-board", "fake-1.2", CHUNKS_3);
  FirmwareUpdateResult const r = rig.update(image);
  ASSERT_TRUE(r.done()) << firmware_update_status_name(r.status);
  EXPECT_EQ(rig.cp.stored_app(), UpdateRig::body(image));
  EXPECT_EQ(rig.cp.commands_of(MsgType::HELLO).size(), 1u) << "one hello after 2 s of silence, its ready answers it";
  EXPECT_TRUE(rig.radio.running());
  EXPECT_EQ(rig.radio.counter_gaps(), 0u) << "the loader counts from its own boot: its first message seen is no gap";
}

TEST(RadioBridleUpdate, BothBootReadiesLostAreFoundWithOneHelloEach) {
  UpdateRig rig;
  rig.cp.lose_boot_ready_after_enter_loader();
  rig.cp.lose_boot_ready_after_fw_end();
  FirmwareUpdateResult const r = rig.update(make_image("fake-board", "fake-1.2", 300));
  ASSERT_TRUE(r.done()) << firmware_update_status_name(r.status);
  EXPECT_EQ(rig.cp.commands_of(MsgType::HELLO).size(), 2u);
  EXPECT_STREQ(rig.radio.firmware_info().version, "fake-1.2");
  EXPECT_EQ(rig.radio.counter_gaps(), 0u) << "a reboot whose boot ready was lost restarts the counter: no gap";
}

TEST(RadioBridleUpdate, ACoprocessorThatStaysSilentAfterEnterLoaderIsAskedWithHelloEvery2sUntilTheWaitEnds) {
  UpdateRig rig;
  rig.cp.set_command_hook([&](MsgType type) {
    if (type == MsgType::ENTER_LOADER)
      rig.cp.set_silent(true);
  });
  uint32_t const before_ms = esphome::millis();
  FirmwareUpdateResult const r = rig.update(make_image("fake-board", "fake-1.2", 300));
  EXPECT_EQ(r.status, FirmwareUpdateStatus::ENTER_FAILED);
  EXPECT_EQ(rig.cp.commands_of(MsgType::HELLO).size(), UPDATE_READY_LIMIT_MS / UPDATE_BOOT_READY_MS - 1)
      << "a hello at 2, 4 and 6 s of an 8 s wait";
  EXPECT_GE(esphome::millis() - before_ms, UPDATE_READY_LIMIT_MS);
}

TEST(RadioBridleUpdate, AnUpdateWhoseBootReadiesArriveAsksWithNoHello) {
  UpdateRig rig;
  ASSERT_TRUE(rig.update(make_image("fake-board", "fake-1.2", 300)).done());
  EXPECT_EQ(rig.cp.commands_of(MsgType::HELLO).size(), 0u);
}

// === Starting in the loader ===

TEST(RadioBridleUpdate, ACoprocessorWithoutAValidFirmwareStartsInTheLoaderAndIsUpdatedFromThere) {
  UpdateRig rig(true, true, true);
  EXPECT_EQ(rig.radio.link_state(), Link::LOADER);
  EXPECT_FALSE(rig.radio.running());
  RadioFirmwareInfo const info = rig.radio.firmware_info();
  EXPECT_TRUE(info.updatable);
  EXPECT_TRUE(info.in_loader);
  EXPECT_FALSE(info.firmware_valid);
  EXPECT_STREQ(info.board, "fake-board");
  auto const image = make_image("fake-board", "fake-1.2", 300);
  ASSERT_TRUE(rig.update(image).done());
  EXPECT_EQ(rig.cp.commands_of(MsgType::ENTER_LOADER).size(), 0u);
  EXPECT_TRUE(rig.radio.running());
}

TEST(RadioBridleUpdate, AnImageForAnotherBoardIsRefusedInTheLoaderToo) {
  UpdateRig rig(true, true, true);
  EXPECT_EQ(rig.update(make_image("other-board", "fake-1.2", 100)).status, FirmwareUpdateStatus::IMAGE_REFUSED);
  EXPECT_EQ(rig.cp.commands_of(MsgType::FW_BEGIN).size(), 0u);
}

// === An application whose version the hub refuses ===

namespace {
/// A rig whose application reports another minor than this hub speaks.
struct RefusedRig : UpdateRig {
  explicit RefusedRig(bool loader_entry = true) : UpdateRig(loader_entry, true, false, PROTO_MINOR + 1) {}
};
}  // namespace

TEST(RadioBridleUpdate, AnApplicationOfARefusedVersionLeavesTheRadioDownAndOffersTheUpdate) {
  RefusedRig rig;
  EXPECT_FALSE(rig.radio.running());
  EXPECT_EQ(rig.radio.link_state(), Link::LOADER);
  RadioFirmwareInfo const info = rig.radio.firmware_info();
  EXPECT_TRUE(info.updatable);
  EXPECT_TRUE(info.version_refused);
  EXPECT_STREQ(info.version, "");
  EXPECT_EQ(rig.cp.commands_of(MsgType::SET_PARAMS).size(), 0u) << "nothing of the application was configured";
}

TEST(RadioBridleUpdate, ARefusedApplicationIsUpdatedThroughItsLoader) {
  RefusedRig rig;
  auto const image = make_image("fake-board", "fake-1.2", 300);
  FirmwareUpdateResult const r = rig.update(image);
  ASSERT_TRUE(r.done()) << firmware_update_status_name(r.status);
  EXPECT_EQ(rig.cp.commands_of(MsgType::ENTER_LOADER).size(), 1u);
  EXPECT_TRUE(rig.radio.running());
  EXPECT_FALSE(rig.radio.firmware_info().version_refused);
  EXPECT_STREQ(rig.radio.firmware_info().version, "fake-1.2");
}

TEST(RadioBridleUpdate, ARefusedApplicationWithoutALoaderNeedsAnInstallOverUsb) {
  RefusedRig rig(false);
  FirmwareUpdateResult const r = rig.update(make_image("fake-board", "fake-1.2", 300));
  EXPECT_EQ(r.status, FirmwareUpdateStatus::NO_LOADER);
  EXPECT_EQ(rig.cp.commands_of(MsgType::FW_BEGIN).size(), 0u);
  EXPECT_TRUE(rig.radio.firmware_info().version_refused) << "the update can be asked again after a USB install";
}

TEST(RadioBridleUpdate, ARefusedApplicationStillGetsNoImageTheHubWouldRefuseAfterwards) {
  RefusedRig rig;
  EXPECT_EQ(rig.update(make_image("fake-board", "fake-1.2", 100, PROTO_MAJOR, PROTO_MINOR + 1)).status,
            FirmwareUpdateStatus::IMAGE_REFUSED);
  EXPECT_EQ(rig.cp.commands_of(MsgType::ENTER_LOADER).size(), 0u);
}

TEST(RadioBridleUpdate, ARefusedApplicationsLoaderStillChecksTheBoard) {
  RefusedRig rig;
  // The hub knows no board of a refused application; the loader's own board answers and the image is refused.
  EXPECT_EQ(rig.update(make_image("other-board", "fake-1.2", 100)).status, FirmwareUpdateStatus::IMAGE_REFUSED);
  EXPECT_TRUE(rig.cp.in_loader()) << "the radio now waits in its loader for the right image";
}

// === Visible as an unusable radio ===

TEST(RadioBridleUpdate, ARefusedApplicationIsReportedAsAnUnusableRadioWithTheWayOut) {
  RefusedRig rig;
  ASSERT_TRUE(rig.radio.is_failed());
  EXPECT_NE(std::string(rig.radio.failure_reason()).find("coprocessor_firmware_update"), std::string::npos);
  EXPECT_NE(std::string(rig.radio.failure_reason()).find("USB"), std::string::npos);
  ASSERT_TRUE(rig.update(make_image("fake-board", "fake-1.2", 100)).done());
  EXPECT_FALSE(rig.radio.is_failed()) << "the updated co-processor is a radio again";
}

TEST(RadioBridleUpdate, ALoaderAtBootIsReportedAsAnUnusableRadioUntilItIsUpdated) {
  UpdateRig rig(true, true, true);
  ASSERT_TRUE(rig.radio.is_failed());
  EXPECT_NE(std::string(rig.radio.failure_reason()).find("coprocessor_firmware_update"), std::string::npos);
  ASSERT_TRUE(rig.update(make_image("fake-board", "fake-1.2", 100)).done());
  EXPECT_FALSE(rig.radio.is_failed());
}
