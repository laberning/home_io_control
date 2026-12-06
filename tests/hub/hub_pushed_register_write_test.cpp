/// @file hub_pushed_register_write_test.cpp
/// @brief The receive path for a register write that a device pushes to the hub's own node id (ADR 0151): one status
/// read of the device, nothing transmitted, nothing of the frame applied.

#include "hub_core.h"
#include "radio_interface.h"
#include "proto_frame.h"

#include "corpus_test_helpers.h"
#include "log_capture.h"
#include "reading_store.h"
#include "test_helpers.h"
#include "stubs/radio_test_common.h"

#include <cstring>

using namespace esphome::home_io_control;
using test::make_rx_packet;
using test::RxTestableComponent;

namespace {

/// A hub on the controller node id the Thermor Allure captures were taken with, and the dryer it controls.
struct PushFixture {
  esphome::test_clock::ManualClock clock;
  RxTestableComponent comp;
  MockRadio radio;
  IoDevice *dryer = nullptr;

  /// @param declare_dryer False leaves only the unrelated device of setup_rx_test_component() declared.
  explicit PushFixture(bool declare_dryer = true) {
    test::setup_rx_test_component(comp, radio);
    const uint8_t controller[NODE_ID_SIZE] = {0x01, 0x51, 0xF5};
    std::memcpy(comp.node_id_, controller, NODE_ID_SIZE);
    if (!declare_dryer)
      return;
    comp.add_device("495D02");
    dryer = comp.get_device("495D02");
    test::set_kind(*dryer, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER);
  }

  /// The captured push of register 0x0136 (mode) = 0, from the dryer's sibling node.
  RadioRxPacket captured_push() const {
    RadioRxPacket pkt{};
    pkt.len = sizeof(corpus::thermor_allure_exchange_device_pushed_register_report_frame0_bytes);
    std::memcpy(pkt.data, corpus::thermor_allure_exchange_device_pushed_register_report_frame0_bytes, pkt.len);
    pkt.freq_hz = FREQ_CH2;
    return pkt;
  }
};

}  // namespace

TEST(HubPushedRegisterWrite, APushFromTheNodeBelowADeclaredDryerQueuesOneStatusRead) {
  PushFixture fx;

  fx.comp.process_received_packet_(fx.captured_push());
  fx.comp.process_received_packet_(fx.captured_push());

  ASSERT_EQ(fx.comp.op_queue_.size(), 1u) << "the queue keeps one pending read per device";
  EXPECT_EQ(fx.comp.op_queue_.front().type, PendingOperationType::REQUEST_STATUS);
  EXPECT_EQ(fx.comp.op_queue_.front().device_id, "495D02");
}

TEST(HubPushedRegisterWrite, APushFromTheDeclaredDeviceItselfQueuesItsRead) {
  PushFixture fx;
  fx.comp.add_device("495D01");
  test::set_kind(*fx.comp.get_device("495D01"), DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER);
  test::LogCapture log(/*with_text=*/true);

  fx.comp.process_received_packet_(fx.captured_push());

  ASSERT_EQ(fx.comp.op_queue_.size(), 1u);
  EXPECT_EQ(fx.comp.op_queue_.front().device_id, "495D01") << "the sender itself is tried first";
  for (const auto &line : log.lines())
    EXPECT_EQ(line.text.find("(via"), std::string::npos)
        << "a device reporting as itself names no relay: " << line.text;
}

TEST(HubPushedRegisterWrite, ThePushedValueIsNeverShownAndNothingIsTransmitted) {
  PushFixture fx;
  test::store_reading(*fx.dryer, DeviceRegister::TOWEL_MODE, 1);

  fx.comp.process_received_packet_(fx.captured_push());  // writes 0x0136 = 0

  EXPECT_EQ(test::wire_read(*fx.dryer, DeviceRegister::TOWEL_MODE), 1) << "only the read's answer changes the mode";
  EXPECT_EQ(fx.radio.get_send_count(), 0) << "no acknowledgement";
}

TEST(HubPushedRegisterWrite, APushIsLoggedOnceAtDebugAndIsNotAnUnhandledFrame) {
  PushFixture fx;
  test::LogCapture log(/*with_text=*/true);

  fx.comp.process_received_packet_(fx.captured_push());

  size_t pushed_lines = 0;
  for (const auto &line : log.lines()) {
    EXPECT_EQ(line.text.find("unhandled_cmd"), std::string::npos) << line.text;
    if (line.text.find("pushed register 0x0136 = 00") != std::string::npos) {
      EXPECT_EQ(line.level, 'D');
      EXPECT_NE(line.text.find("495D02"), std::string::npos);
      pushed_lines++;
    }
  }
  EXPECT_EQ(pushed_lines, 1u);
}

TEST(HubPushedRegisterWrite, APushFromAnUndeclaredNodeIsHandledAsBefore) {
  PushFixture fx(/*declare_dryer=*/false);
  test::LogCapture log(/*with_text=*/true);

  fx.comp.process_received_packet_(fx.captured_push());

  EXPECT_TRUE(fx.comp.op_queue_.empty());
  EXPECT_EQ(fx.radio.get_send_count(), 0);
  bool unhandled = false;
  for (const auto &line : log.lines())
    unhandled = unhandled || line.text.find("unhandled_cmd") != std::string::npos;
  EXPECT_TRUE(unhandled);
}

TEST(HubPushedRegisterWrite, APushForADeviceWithoutAStatusReadIsHandledAsBefore) {
  PushFixture fx(/*declare_dryer=*/false);
  fx.comp.add_device("495D02");
  test::set_kind(*fx.comp.get_device("495D02"), DeviceType::ELECTRICAL_HEATER, 0,
                 DeviceModel::PILOT_WIRE_INTERFACE);  // carries NO_STATUS_READ
  test::LogCapture log(/*with_text=*/true);

  fx.comp.process_received_packet_(fx.captured_push());

  EXPECT_TRUE(fx.comp.op_queue_.empty());
  bool unhandled = false;
  for (const auto &line : log.lines()) {
    EXPECT_EQ(line.text.find("reading it"), std::string::npos) << line.text;
    unhandled = unhandled || line.text.find("unhandled_cmd") != std::string::npos;
  }
  EXPECT_TRUE(unhandled);
}

TEST(HubPushedRegisterWrite, AWriteAddressedToAnotherNodeQueuesNothing) {
  PushFixture fx;
  RadioRxPacket pkt = fx.captured_push();
  IoFrame frame;
  ASSERT_TRUE(parse(pkt.data, pkt.len, frame));
  const uint8_t other[NODE_ID_SIZE] = {0x01, 0x51, 0xF6};
  set_dst(frame, other);

  fx.comp.process_received_packet_(make_rx_packet(frame));

  EXPECT_TRUE(fx.comp.op_queue_.empty());
}
