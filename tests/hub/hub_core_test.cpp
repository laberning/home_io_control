#include "hub_core.h"
#include "hub_internal.h"
#include "radio_interface.h"
#include "proto_frame.h"
#include "esphome/core/component.h"
#include "esphome/components/wifi/wifi_component.h"

#include "bridle_stand_in.h"
#include "fake_byte_stream.h"
#include "fake_coprocessor.h"
#include "test_helpers.h"
#include "log_capture.h"
#include "oneway_controller.h"
#include "stubs/radio_test_common.h"
#include "test_bands.h"
#include "hub_rig.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace esphome::home_io_control;
using test::make_rx_packet;
using test::RxTestableComponent;
using test::setup_rx_test_component;
using test::TestableHubComponent;

// ============================================================================
// HubCore test suite
// ============================================================================
// Device registry, stored-ID helpers, and pending operation queuing.

// ========================================================================================
// Device management tests
// ========================================================================================

TEST(HubCore, DeviceAddAndLookup) {
  TestableHubComponent comp;
  comp.set_node_id("C0FFEE");                               // 3 bytes
  comp.set_system_key("5B8E21F76C0A934D18F5A2E9B317C6D0");  // 16 bytes

  // Pretend setup called by manually initializing needed fields
  comp.node_id_[0] = 0xC0;
  comp.node_id_[1] = 0xFF;
  comp.node_id_[2] = 0xEE;
  static const uint8_t key[] = {0x5B, 0x8E, 0x21, 0xF7, 0x6C, 0x0A, 0x93, 0x4D,
                                0x18, 0xF5, 0xA2, 0xE9, 0xB3, 0x17, 0xC6, 0xD0};
  std::memcpy(comp.system_key_, key, AES_KEY_SIZE);
  comp.initialized_ = true;
  comp.radio_ = new MockRadio();

  // Add device
  comp.add_device("ABC123");  // valid node ID
  EXPECT_NE(comp.get_device("ABC123"), nullptr) << "device should be found after add";

  // Adding same device twice should be no-op
  comp.add_device("ABC123");
  EXPECT_NE(comp.get_device("ABC123"), nullptr) << "device should still be found after duplicate add";

  // Unknown device returns nullptr
  EXPECT_EQ(comp.get_device("000000"), nullptr) << "all-zero node ID should not be found";
  EXPECT_EQ(comp.get_device("123456"), nullptr) << "random node ID should not be found";

  delete comp.radio_;
}

TEST(HubCore, AddDeviceClearsUnknownType) {
  TestableHubComponent comp;
  comp.node_id_[0] = 0xC0;
  comp.node_id_[1] = 0xFF;
  comp.node_id_[2] = 0xEE;
  static const uint8_t key[] = {0x5B, 0x8E, 0x21, 0xF7, 0x6C, 0x0A, 0x93, 0x4D,
                                0x18, 0xF5, 0xA2, 0xE9, 0xB3, 0x17, 0xC6, 0xD0};
  std::memcpy(comp.system_key_, key, AES_KEY_SIZE);
  comp.initialized_ = true;
  comp.radio_ = new MockRadio();

  comp.add_device("ABC123");
  auto *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->type, DeviceType::UNKNOWN) << "newly added device should start as UNKNOWN type";
  EXPECT_EQ(dev->position, UNKNOWN_POSITION) << "newly added device should have UNKNOWN_POSITION";
  EXPECT_TRUE(dev->is_stopped) << "newly added device should be marked stopped";

  delete comp.radio_;
}

TEST(HubCore, AddDeviceStoresDeclaredMetadata) {
  TestableHubComponent comp;
  comp.initialized_ = true;
  comp.radio_ = new MockRadio();

  comp.add_device("ABC123", {.type = DeviceType::HORIZONTAL_AWNING, .subtype = 5, .invert_override = true});
  auto *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->type, DeviceType::HORIZONTAL_AWNING) << "declared device type should be stored";
  EXPECT_EQ(dev->subtype, 5u) << "declared subtype should be stored";
  EXPECT_TRUE(dev->inverted) << "explicit inversion should be stored";

  delete comp.radio_;
}

TEST(HubCore, SetDeviceStatusPollIntervalStoresValue) {
  TestableHubComponent comp;
  comp.initialized_ = true;
  comp.radio_ = new MockRadio();

  comp.add_device("ABC123");
  comp.set_device_status_poll_interval("ABC123", 2500);

  EXPECT_EQ(comp.poll_policy_.get_interval("ABC123"), 2500u)
      << "configured poll interval should be stored in the poll policy";

  delete comp.radio_;
}

// ========================================================================================
// setup() failure reasons and dump_config() section order
// ========================================================================================

namespace {
constexpr const char *VALID_NODE_ID = "C0FFEE";
constexpr const char *VALID_SYSTEM_KEY = "00112233445566778899AABBCCDDEEFF";

// A well-formed hub whose radio_type the caller picks; setup() then fails at the radio step.
void configure_hub_for_setup(TestableHubComponent &comp, const char *radio_type) {
  comp.set_node_id(VALID_NODE_ID);
  comp.set_system_key(VALID_SYSTEM_KEY);
  comp.set_radio_type(radio_type);
}

/// Records the order in which dump_config() asks the radio for its sections.
class SectionRecordingRadio : public MockRadio {
 public:
  void dump_front_end() override { sections.push_back("front_end"); }
  void dump_debug() override { sections.push_back("debug"); }
  std::vector<std::string> sections;
};
}  // namespace

TEST(HubCore, SetupNamesTheRadioTypeWhenNoDriverCanBeBuilt) {
  TestableHubComponent comp;
  configure_hub_for_setup(comp, "not_a_chip");

  comp.setup();

  EXPECT_TRUE(comp.is_failed());
  EXPECT_EQ(comp.radio_, nullptr);
  EXPECT_NE(comp.radio_failure_reason_.find("not_a_chip"), std::string::npos) << comp.radio_failure_reason_;
}

TEST(HubCore, SetupRaisesTheBlockingWarningPastAWholeExchange) {
  // ESPHome keeps warn_if_blocking_over_ in centiseconds: 250 means 2.5 s, not 250 ms. The threshold
  // has to cover one whole exchange, or every failing command would log a blocking warning.
  TestableHubComponent comp;
  configure_hub_for_setup(comp, "not_a_chip");

  comp.setup();

  EXPECT_EQ(comp.warn_if_blocking_over_, 250u) << "2.5 s in centiseconds";
  EXPECT_GE(comp.warn_if_blocking_over_ * 10u, esphome::home_io_control::EXCHANGE_TOTAL_BUDGET_MS);
}

TEST(HubCore, SetupReportsAMissingRequiredPinAsNoDriver) {
  for (const char *radio_type : {"sx1276", "sx1276_software"}) {
    TestableHubComponent comp;
    configure_hub_for_setup(comp, radio_type);  // no dio0_pin configured

    comp.setup();

    EXPECT_TRUE(comp.is_failed());
    EXPECT_EQ(comp.radio_, nullptr);
    EXPECT_NE(comp.radio_failure_reason_.find(std::string("'") + radio_type + "'"), std::string::npos)
        << comp.radio_failure_reason_;
  }
}

/// `radio_type` alone decides which of the chip's two drivers the hub builds (ADR 0170).
TEST(HubCore, RadioTypeSelectsTheSx1276Driver) {
  for (const char *radio_type : {"sx1276", "sx1276_software"}) {
    TestableHubComponent comp;
    MockPin dio0;
    configure_hub_for_setup(comp, radio_type);
    comp.set_dio0_pin(&dio0);
    const char *log_name = nullptr;

    std::unique_ptr<esphome::home_io_control::RadioDriver> radio(comp.select_and_construct_radio_(&log_name));

    ASSERT_NE(radio, nullptr) << radio_type;
    EXPECT_STREQ(radio->chip_name(), radio_type);
  }
}

// === Wi-Fi coexistence: the engine's frequency to avoid and the boot hint ===

namespace {
/// Points the stubbed Wi-Fi singleton at a component on `channel` for the test's duration.
struct WifiGuard {
  esphome::wifi::WiFiComponent component;
  esphome::wifi::WiFiComponent *saved = esphome::wifi::global_wifi_component;
  explicit WifiGuard(int32_t channel, bool connected = true) {
    component.connected_ = connected;
    component.channel_ = channel;
    esphome::wifi::global_wifi_component = &component;
  }
  ~WifiGuard() { esphome::wifi::global_wifi_component = saved; }
};

/// A radio that carries the protocol on the 2.4 GHz band of the Bridle driver (2425, 2450 and 2475 MHz).
class Air2g4Radio : public MockRadio {
 public:
  Air2g4Radio() { this->set_band(esphome::home_io_control::bridle::IO_2G4_BAND); }
};

size_t info_lines_naming_wifi(const test::LogCapture &log) {
  return static_cast<size_t>(std::count_if(log.lines().begin(), log.lines().end(), [](const auto &line) {
    return line.level == 'I' && line.text.rfind("Wi-Fi channel", 0) == 0;
  }));
}
}  // namespace

TEST(HubWifi, TheHubGivesTheEngineTheCentreOfItsWifiChannelOrNothing) {
  TestableHubComponent comp;
  EXPECT_EQ(comp.wifi_centre_hz(), 0U) << "no Wi-Fi component";
  {
    WifiGuard wifi(6, /*connected=*/false);
    EXPECT_EQ(comp.wifi_centre_hz(), 0U) << "not connected";
  }
  WifiGuard wifi(6);
  EXPECT_EQ(comp.wifi_centre_hz(), 2437000000U);
}

TEST(HubWifi, TheEngineKeepsARequestOffTheChannelNearTheHubsWifi) {
  TestableHubComponent comp;
  Air2g4Radio radio;
  comp.radio_ = &radio;
  WifiGuard wifi(8);  // 2447 MHz: 3 MHz from the 2450 MHz channel, 22 and 28 MHz from the others
  const ChannelSet channels = comp.exchange_engine_.request_channels(false);
  EXPECT_FALSE(channels.contains(FREQ_CH2));
  EXPECT_EQ(channels.count(), 2U);
}

TEST(HubWifi, WithoutWifiTheEngineKeepsEveryChannel) {
  TestableHubComponent comp;
  Air2g4Radio radio;
  comp.radio_ = &radio;
  EXPECT_EQ(comp.exchange_engine_.request_channels(false), ChannelSet::all());
}

TEST(HubWifi, TheHintNamesTheIoChannelGivenUpAndTheWifiChannelsThatGiveUpNoneOnce) {
  TestableHubComponent comp;
  Air2g4Radio radio;
  comp.radio_ = &radio;
  WifiGuard wifi(8);
  test::LogCapture log(/*with_text=*/true);

  EXPECT_TRUE(comp.log_wifi_coexistence_hint_());
  EXPECT_TRUE(comp.wifi_hint_done_);

  ASSERT_EQ(info_lines_naming_wifi(log), 1U);
  const auto line = std::find_if(log.lines().begin(), log.lines().end(),
                                 [](const auto &l) { return l.text.rfind("Wi-Fi channel", 0) == 0; });
  EXPECT_EQ(line->text,
            "Wi-Fi channel 8 is close to io channel 2450 MHz; requests use the other io channels. Wi-Fi channel 1 or "
            "13 keeps 2450 MHz in use");
}

TEST(HubWifi, TheHintNamesBothChannelsWhenTheGuardCoversTwo) {
  TestableHubComponent comp;
  Air2g4Radio radio;
  comp.radio_ = &radio;
  WifiGuard wifi(6);  // 2437 MHz: 12 MHz from 2425 and 13 MHz from 2450
  test::LogCapture log(/*with_text=*/true);

  EXPECT_TRUE(comp.log_wifi_coexistence_hint_());

  ASSERT_EQ(info_lines_naming_wifi(log), 1U);
  EXPECT_TRUE(std::any_of(log.lines().begin(), log.lines().end(), [](const auto &l) {
    return l.text.find("io channel 2450 MHz and 2425 MHz;") != std::string::npos;
  })) << "channel 2 first, as IO_CHANNELS orders them";
}

TEST(HubWifi, TheHintWaitsForWifiToConnect) {
  TestableHubComponent comp;
  Air2g4Radio radio;
  comp.radio_ = &radio;
  {
    WifiGuard wifi(8, /*connected=*/false);
    EXPECT_FALSE(comp.log_wifi_coexistence_hint_());
    EXPECT_FALSE(comp.wifi_hint_done_);
  }
  EXPECT_FALSE(comp.log_wifi_coexistence_hint_()) << "no Wi-Fi component at all";
  EXPECT_FALSE(comp.wifi_hint_done_);
  WifiGuard wifi(8);
  EXPECT_TRUE(comp.log_wifi_coexistence_hint_());
}

TEST(HubWifi, TheHintIsSilentAndNothingChangesOnThe868Band) {
  TestableHubComponent comp;
  MockRadio radio;  // the 868 MHz band
  comp.radio_ = &radio;
  for (int32_t channel = 1; channel <= 14; channel++) {
    comp.wifi_hint_done_ = false;
    WifiGuard wifi(channel);
    test::LogCapture log(/*with_text=*/true);
    EXPECT_FALSE(comp.log_wifi_coexistence_hint_()) << channel;
    EXPECT_EQ(info_lines_naming_wifi(log), 0U) << channel;
    EXPECT_EQ(comp.exchange_engine_.request_channels(false), ChannelSet::all()) << channel;
    EXPECT_EQ(comp.exchange_engine_.request_channels(true), ChannelSet::only(FREQ_CH2)) << channel;
  }
}

TEST(HubWifi, TheLoopEvaluatesTheHintUntilWifiHasAChannel) {
  TestableHubComponent comp;
  Air2g4Radio radio;
  comp.radio_ = &radio;
  comp.initialized_ = true;
  comp.loop();
  EXPECT_FALSE(comp.wifi_hint_done_) << "no Wi-Fi yet: asked again on the next loop";
  WifiGuard wifi(8);
  test::LogCapture log(/*with_text=*/true);
  comp.loop();
  EXPECT_TRUE(comp.wifi_hint_done_);
  comp.loop();
  EXPECT_EQ(info_lines_naming_wifi(log), 1U) << "decided once, not on every loop";
  comp.radio_ = nullptr;
}

// === A Bridle co-processor: the composition root builds the driver over the configured UART ===

namespace {
/// The UART bus the hub is configured with, backed by a scripted co-processor's byte stream.
class StreamUart : public esphome::uart::UARTComponent {
 public:
  explicit StreamUart(FakeByteStream &stream) : stream_(stream) {}
  void write_array(const uint8_t *data, size_t len) override { stream_.write(data, len); }
  bool read_array(uint8_t *data, size_t len) override { return stream_.read(data, len) == len; }
  size_t available() override { return stream_.available(); }
  esphome::uart::UARTFlushResult flush() override {
    stream_.flush();
    return esphome::uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS;
  }

 private:
  FakeByteStream &stream_;
};

/// A hub configured for `radio_type: bridle` on one band, over a FakeCoprocessor of that band; `setup()` is the
/// test's to call.
template<class Band> struct BridleHub {
  esphome::test_clock::ManualClock clock;
  FakeByteStream stream;
  FakeCoprocessor cp;
  FakeResetLine reset;
  MockPin busy;  // only read by the LR1121 boot-time bootloader probe, which the host build always compiles in
  StreamUart uart;
  TestableHubComponent comp;

  explicit BridleHub(const char *band) : cp(stream, Band::config()), uart(stream) {
    reset.on_release = [this] { cp.boot(); };
    configure_hub_for_setup(comp, "bridle");
    comp.set_bridle_band(band);
    comp.set_rst_pin(&reset);
    comp.set_busy_pin(&busy);
    comp.set_uart_parent(&uart);
  }
};
}  // namespace

TEST(HubCore, RadioTypeBridleBuildsTheBridleDriverOverTheConfiguredUart) {
  MockPin rst;
  esphome::test_clock::ManualClock clock;
  FakeByteStream stream;
  StreamUart uart(stream);
  TestableHubComponent comp;
  comp.set_radio_type("bridle");
  comp.set_rst_pin(&rst);
  comp.set_uart_parent(&uart);
  const char *chip = nullptr;

  RadioDriver *radio = comp.select_and_construct_radio_(&chip);

  ASSERT_NE(radio, nullptr);
  EXPECT_STREQ(radio->chip_name(), "bridle");
  EXPECT_STREQ(chip, "Bridle");
  EXPECT_EQ(radio->band().air_hz[1], esphome::home_io_control::bridle::IO_2G4_BAND.air_hz[1])
      << "the 2.4 GHz band is the default";
  delete radio;
}

TEST(HubCore, TheBridleBandOfTheConfigurationPicksTheProfile) {
  MockPin rst;
  esphome::test_clock::ManualClock clock;
  FakeByteStream stream;
  StreamUart uart(stream);
  TestableHubComponent comp;
  comp.set_radio_type("bridle");
  comp.set_rst_pin(&rst);
  comp.set_uart_parent(&uart);
  comp.set_bridle_band("io_868");
  const char *chip = nullptr;

  RadioDriver *radio = comp.select_and_construct_radio_(&chip);

  ASSERT_NE(radio, nullptr);
  EXPECT_EQ(radio->band().air_hz[1], IO_868_BAND.air_hz[1]);
  delete radio;
}

TEST(HubCore, RadioTypeBridleWithoutAUartBuildsNoDriver) {
  TestableHubComponent comp;
  configure_hub_for_setup(comp, "bridle");

  comp.setup();

  EXPECT_TRUE(comp.is_failed());
  EXPECT_EQ(comp.radio_, nullptr);
  EXPECT_NE(comp.radio_failure_reason_.find("bridle"), std::string::npos) << comp.radio_failure_reason_;
}

TEST(HubCore, SetupBringsUpTheCoprocessorAndStartsTheHub) {
  BridleHub<Coprocessor2g4> hub("io_2g4");

  hub.comp.setup();

  EXPECT_FALSE(hub.comp.is_failed()) << hub.comp.radio_failure_reason_;
  EXPECT_TRUE(hub.comp.initialized_);
  ASSERT_NE(hub.comp.radio_, nullptr);
  EXPECT_STREQ(hub.comp.radio_->chip_name(), "bridle");
  EXPECT_FALSE(hub.cp.commands().empty()) << "the driver spoke to the co-processor over the configured UART";
  delete hub.comp.radio_;
  hub.comp.radio_ = nullptr;
}

// setup() makes the hub the driver's state listener: a co-processor that restarts with other firmware while the hub
// runs reaches the radio state callbacks from the hub's own loop, with no poll.
TEST(HubCore, SetupListensToTheDriverSoACoprocessorRestartWithOtherFirmwareReachesTheCallbacks) {
  BridleHub<Coprocessor2g4> hub("io_2g4");
  size_t callbacks = 0;
  std::string seen_version;
  hub.comp.add_radio_state_callback([&] {
    callbacks++;
    seen_version = hub.comp.radio_->firmware_info().version;
  });
  hub.comp.setup();
  ASSERT_TRUE(hub.comp.initialized_);
  hub.comp.loop();
  ASSERT_EQ(callbacks, 1u) << "the start state";

  hub.cp.set_advertised_fw_version("fake-9.9");
  hub.cp.reboot(esphome::home_io_control::bridle::ResetCause::SOFT);
  for (int t = 0; t < 3000 && seen_version != "fake-9.9"; t += 5) {
    esphome::test_clock::advance_ms(5);
    hub.comp.loop();
  }

  EXPECT_EQ(seen_version, "fake-9.9");
  EXPECT_GT(callbacks, 1u);
  delete hub.comp.radio_;
  hub.comp.radio_ = nullptr;
}

// The call in setup() that hands the band's default to the registry (ADR 0132): a device that declares no
// `low_power:` takes it, a declared value stays.
TEST(HubCore, AfterSetupOnThe2g4BandADeviceWithoutLowPowerIsLowPowerAndOneDeclaringFalseIsNot) {
  BridleHub<Coprocessor2g4> hub("io_2g4");
  hub.comp.setup();
  ASSERT_TRUE(hub.comp.initialized_) << hub.comp.radio_failure_reason_;

  hub.comp.add_device("AABBCC", DeviceConfig{});
  DeviceConfig declared_false{};
  declared_false.low_power = false;
  hub.comp.add_device("DDEEFF", declared_false);
  DeviceConfig declared_true{};
  declared_true.low_power = true;
  hub.comp.add_device("112233", declared_true);

  EXPECT_TRUE(hub.comp.get_device("AABBCC")->low_power) << "the band's default";
  EXPECT_FALSE(hub.comp.get_device("DDEEFF")->low_power) << "declared false";
  EXPECT_TRUE(hub.comp.get_device("112233")->low_power);
  delete hub.comp.radio_;
  hub.comp.radio_ = nullptr;
}

TEST(HubCore, AfterSetupOnThe868BandADeviceWithoutLowPowerIsNotLowPower) {
  BridleHub<Coprocessor868> hub("io_868");
  hub.comp.setup();
  ASSERT_TRUE(hub.comp.initialized_) << hub.comp.radio_failure_reason_;

  hub.comp.add_device("AABBCC", DeviceConfig{});
  DeviceConfig declared_true{};
  declared_true.low_power = true;
  hub.comp.add_device("112233", declared_true);

  EXPECT_FALSE(hub.comp.get_device("AABBCC")->low_power) << "the 868 MHz band's default";
  EXPECT_TRUE(hub.comp.get_device("112233")->low_power);
  delete hub.comp.radio_;
  hub.comp.radio_ = nullptr;
}

TEST(HubCore, DumpConfigNamesTheCoprocessorsLinkBandAndTxPower) {
  TestableHubComponent comp;
  comp.set_radio_type("bridle");
  comp.set_bridle_band("io_2g4");
  comp.set_bridle_trace(true);
  {
    test::LogCapture log(/*with_text=*/true);
    comp.dump_config();
    const auto has = [&log](const std::string &text) {
      return std::any_of(log.lines().begin(), log.lines().end(),
                         [&text](const auto &line) { return line.level == 'C' && line.text == text; });
    };
    EXPECT_TRUE(has("  Co-processor link: UART (missing), band io_2g4, trace on"));
    EXPECT_TRUE(has("  TX Power: the radio's maximum"));
  }
  comp.set_tx_power_dbm(-4);
  test::LogCapture log(/*with_text=*/true);
  comp.dump_config();
  EXPECT_TRUE(std::any_of(log.lines().begin(), log.lines().end(),
                          [](const auto &line) { return line.text == "  TX Power: -4 dBm requested"; }));
}

TEST(HubCore, SetupKeepsTheDriversOwnReasonWhenInitFails) {
  // The hub's SPI stub reads back zeros, so the SX1276 version check fails inside the real driver.
  MockPin rst, dio0, dio4;
  MockPin busy;  // only read by the LR1121 boot-time bootloader probe, which the host build always compiles in
  TestableHubComponent comp;
  configure_hub_for_setup(comp, "sx1276");
  comp.set_rst_pin(&rst);
  comp.set_dio0_pin(&dio0);
  comp.set_dio4_pin(&dio4);
  comp.set_busy_pin(&busy);

  comp.setup();

  EXPECT_TRUE(comp.is_failed());
  EXPECT_EQ(comp.radio_, nullptr) << "a failed driver must be dropped";
  EXPECT_NE(comp.radio_failure_reason_.find("SX1276 not found"), std::string::npos)
      << "the reason must be copied out before the driver is deleted: " << comp.radio_failure_reason_;
}

// After the radio's init() the hub asks it whether it can carry the tuning (RadioDriver::accepts_tuning()); a
// refusal fails setup before anything can reach the radio, and a wake-up is never shortened to fit.
TEST(HubCore, SetupFailsAndStaysUninitializedWhenTheRadioRefusesTheTuning) {
  TestableHubComponent comp;
  MockRadio radio;
  radio.set_refuses_tuning(true);
  comp.radio_ = &radio;

  comp.start_initialized_radio_("Mock");

  EXPECT_TRUE(comp.is_failed());
  EXPECT_FALSE(comp.initialized_) << "no entity or action may reach a radio that refused the tuning";
  comp.radio_ = nullptr;
}

TEST(HubCore, SetupAsksAboutTheConvertedLegacyWakeUpAndStartsWhenTheRadioAccepts) {
  TestableHubComponent comp;
  comp.tuning_.legacy_preamble_bytes.low_power_wake = 2048;  // 426.67 ms on a raw byte stream
  MockRadio radio;
  comp.radio_ = &radio;

  comp.start_initialized_radio_("Mock");

  EXPECT_FALSE(comp.is_failed());
  EXPECT_TRUE(comp.initialized_);
  EXPECT_NEAR(radio.checked_wake_ms(), 426.67F, 0.01F) << "the radio judges the wake-up it will be asked to send";
  comp.radio_ = nullptr;
}

TEST(HubCore, DumpConfigAsksTheRadioForFrontEndBeforeChipDiagnostics) {
  TestableHubComponent comp;
  auto *radio = new SectionRecordingRadio();
  comp.radio_ = radio;

  comp.dump_config();

  ASSERT_EQ(radio->sections.size(), 2u);
  EXPECT_EQ(radio->sections[0], "front_end") << "the board section comes before the chip's diagnostic block";
  EXPECT_EQ(radio->sections[1], "debug");
  delete comp.radio_;
  comp.radio_ = nullptr;
}

namespace {
/// @return How many recorded config lines use @p format.
size_t config_lines_with(const test::LogCapture &log, const std::string &format) {
  return static_cast<size_t>(std::count_if(log.lines().begin(), log.lines().end(), [&format](const auto &line) {
    return line.level == 'C' && line.format == format;
  }));
}

/// Configures a light identity at node 4B7AB3, the address the `drives:` links below are keyed by.
void add_kitchen_identity(TestableHubComponent &comp) {
  OneWayControllerIdentity identity{};
  identity.id = "kitchen_1w";
  const uint8_t node[NODE_ID_SIZE] = {0x4B, 0x7A, 0xB3};
  std::memcpy(identity.node_id, node, NODE_ID_SIZE);
  identity.io_device_type = DeviceType::LIGHT;
  comp.add_oneway_controller(identity);
}
}  // namespace

// A `drives:` link shares the registry's remote map with the real remote links (ADR 0116). The boot log lists it
// under its identity, not as a linked remote, so a reader does not take the identity for a physical remote.
TEST(HubCore, DumpConfigListsADrivenDeviceUnderItsIdentityNotAsALinkedRemote) {
  TestableHubComponent comp;
  add_kitchen_identity(comp);
  comp.add_device("DBD50E");
  comp.add_device("30E1F2");
  comp.add_oneway_driven_device("4B7AB3", "DBD50E");
  comp.add_linked_remote("A1B2C3", "30E1F2");

  test::LogCapture log;
  comp.dump_config();

  EXPECT_EQ(config_lines_with(log, "      drives device %s"), 1u) << "the driven device is listed under its identity";
  EXPECT_EQ(config_lines_with(log, "    - remote %s -> device %s"), 1u)
      << "only the real remote is listed as a linked remote";
  EXPECT_EQ(config_lines_with(log, "  Linked Remotes: %zu"), 1u);
}

TEST(HubCore, DumpConfigPrintsNoLinkedRemotesSectionWhenOnlyIdentitiesDriveDevices) {
  TestableHubComponent comp;
  add_kitchen_identity(comp);
  comp.add_device("DBD50E");
  comp.add_oneway_driven_device("4B7AB3", "DBD50E");

  test::LogCapture log;
  comp.dump_config();

  EXPECT_EQ(config_lines_with(log, "  Linked Remotes: %zu"), 0u);
  EXPECT_EQ(config_lines_with(log, "    - remote %s -> device %s"), 0u);
  EXPECT_EQ(config_lines_with(log, "      drives device %s"), 1u);
}

namespace {

/// Number of warning lines about `low_power_wake_ms` the capture holds.
size_t wake_warnings(const test::LogCapture &log) {
  return static_cast<size_t>(std::count_if(log.lines().begin(), log.lines().end(), [](const auto &line) {
    return line.level == 'W' && line.format.find("low_power_wake_ms") != std::string::npos;
  }));
}

/// Adds a one-way identity with the given handle, manufacturer and power class.
void add_wake_identity(TestableHubComponent &comp, const char *id, uint8_t manufacturer, OneWayPowerClass power_class) {
  OneWayControllerIdentity identity{};
  identity.id = id;
  identity.manufacturer = manufacturer;
  identity.power_class = power_class;
  comp.add_oneway_controller(identity);
}

}  // namespace

// The wake-up advice (ADR 0118): one warning at boot for a Somfy low-power identity when the wake-up is long, none
// at the default, none for a VELUX-only setup, and one more after a run-time change.
TEST(HubCore, DumpConfigWarnsOnceWhenTheWakeUpIsTooLongForASomfyLowPowerIdentity) {
  TestableHubComponent comp;
  add_wake_identity(comp, "awning", MANUFACTURER_SOMFY, OneWayPowerClass::LOW_POWER);
  add_wake_identity(comp, "blind", MANUFACTURER_SOMFY, OneWayPowerClass::LOW_POWER);
  comp.tuning_.low_power_wake_ms = 600.0F;

  test::LogCapture log;
  comp.dump_config();

  EXPECT_EQ(wake_warnings(log), 1u) << "one line for the setup, not one per identity";
}

TEST(HubCore, DumpConfigDoesNotWarnAboutTheDefaultWakeUp) {
  TestableHubComponent comp;
  add_wake_identity(comp, "awning", MANUFACTURER_SOMFY, OneWayPowerClass::LOW_POWER);

  test::LogCapture log;
  comp.dump_config();

  EXPECT_EQ(wake_warnings(log), 0u);
}

TEST(HubCore, DumpConfigDoesNotWarnAboutALongWakeUpForAVeluxOnlySetup) {
  TestableHubComponent comp;
  add_wake_identity(comp, "roof", MANUFACTURER_VELUX, OneWayPowerClass::LOW_POWER);
  comp.tuning_.low_power_wake_ms = 600.0F;

  test::LogCapture log;
  comp.dump_config();

  EXPECT_EQ(wake_warnings(log), 0u);
}

TEST(HubCore, ChangingTheWakeUpAtRunTimeWarnsAgainOnlyWhenItIsTooLong) {
  TestableHubComponent comp;
  MockRadio radio;
  comp.radio_ = &radio;
  add_wake_identity(comp, "awning", MANUFACTURER_SOMFY, OneWayPowerClass::LOW_POWER);

  test::LogCapture log;
  comp.update_tuning_number("low_power_wake_ms", 510.0F);
  EXPECT_EQ(wake_warnings(log), 0u);
  comp.update_tuning_number("low_power_wake_ms", 600.0F);
  EXPECT_EQ(wake_warnings(log), 1u);
  comp.update_tuning_number("start_preamble_ms", 12.0F);
  EXPECT_EQ(wake_warnings(log), 1u) << "another setting does not repeat the advice";
}

// The boot log names the start reply window in effect and, per device, where its `low_power` value comes from
// (ADR 0132). The band is invented (tests/support/test_bands.h).
TEST(HubCore, DumpConfigNamesTheStartReplyWindowAndWhereEachDevicesLowPowerComesFrom) {
  TestableHubComponent comp;
  MockRadio radio;
  IoBand band = test_bands::second_band();
  band.low_power_by_default = false;  // setup() hands the default to the registry; this test does not run it
  radio.set_band(band);
  comp.radio_ = &radio;
  DeviceConfig declared{};
  declared.low_power = true;
  comp.add_device("AABBCC", declared);
  comp.add_device("DDEEFF", DeviceConfig{});

  {
    test::LogCapture log(/*with_text=*/true);
    comp.dump_config();
    std::vector<std::string> lines;
    for (const auto &line : log.lines()) {
      if (line.level == 'C')
        lines.push_back(line.text);
    }
    const auto has = [&lines](const std::string &text) {
      return std::find(lines.begin(), lines.end(), text) != lines.end();
    };
    EXPECT_TRUE(has("  Start reply window: 80 ms (the radio's band)"));
    EXPECT_TRUE(has("    AABBCC low_power: yes (declared in YAML)"));
    EXPECT_TRUE(has("    DDEEFF low_power: no (band default)"));
  }

  comp.tuning_.exchange_start_response_wait_ms = 900;
  test::LogCapture log(/*with_text=*/true);
  comp.dump_config();
  EXPECT_TRUE(std::any_of(log.lines().begin(), log.lines().end(), [](const auto &line) {
    return line.text == "  Start reply window: 900 ms (tuning: exchange_start_response_wait_ms)";
  }));
  comp.radio_ = nullptr;
}

TEST(HubCore, DumpConfigStillDumpsSectionsOfARadioThatFailedAfterSetup) {
  // A radio that latched a runtime failure gets an extra error line, but its sections still print:
  // the front-end and register state are exactly what someone diagnosing the failure needs.
  class FailedRadio : public SectionRecordingRadio {
   public:
    [[nodiscard]] bool is_failed() const override { return true; }
  };
  TestableHubComponent comp;
  auto *radio = new FailedRadio();
  comp.radio_ = radio;

  comp.dump_config();  // failure_reason() is null here: the "no recorded cause" branch

  EXPECT_EQ(radio->sections.size(), 2u);
  delete comp.radio_;
  comp.radio_ = nullptr;
}

TEST(HubCore, LoopReportsARadioThatFailsAfterSetupOnce) {
  // A runtime BUSY timeout latches the driver failed while the component keeps running; loop() must
  // raise ESPHome's warning status when that happens, and only once.
  TestableHubComponent comp;
  auto *radio = new LatchingRadio();
  comp.attach_radio(radio);
  comp.initialized_ = true;

  comp.loop();
  EXPECT_FALSE(comp.status_has_warning()) << "a healthy radio raises no warning";

  radio->latch("BUSY stuck high");
  comp.loop();
  comp.loop();

  EXPECT_TRUE(comp.status_has_warning());
  EXPECT_EQ(comp.status_warning_count_, 1u) << "reported once, not on every loop";
  delete comp.radio_;
  comp.radio_ = nullptr;
}

TEST(HubCore, LoopClearsTheReportWhenTheRadioTakesItsFailureBack) {
  // A co-processor in its loader is reported as a failed radio; the update that brings it back clears the
  // warning and the devices' Active Issue without a reboot, and a later failure is reported again.
  TestableHubComponent comp;
  auto *radio = new LatchingRadio();
  comp.attach_radio(radio);
  comp.initialized_ = true;

  radio->latch("loader without firmware");
  comp.loop();
  ASSERT_TRUE(comp.radio_stopped_responding());
  ASSERT_TRUE(comp.status_has_warning());

  radio->unlatch();
  comp.loop();
  EXPECT_FALSE(comp.radio_stopped_responding());
  EXPECT_FALSE(comp.status_has_warning());

  radio->latch("loader without firmware");
  comp.loop();
  comp.loop();
  EXPECT_TRUE(comp.radio_stopped_responding());
  EXPECT_EQ(comp.status_warning_count_, 1u) << "reported again, once";
  delete comp.radio_;
  comp.radio_ = nullptr;
}

TEST(HubCore, DumpConfigSurvivesAFailedSetupWithNoRadio) {
  TestableHubComponent comp;
  configure_hub_for_setup(comp, "not_a_chip");
  comp.setup();
  ASSERT_EQ(comp.radio_, nullptr);

  comp.dump_config();  // must not dereference the deleted/absent driver

  EXPECT_FALSE(comp.radio_failure_reason_.empty());
}

TEST(HubCore, LoopQueuesSettlePollWithoutConfiguredInterval) {
  TestableHubComponent comp;
  comp.initialized_ = true;
  comp.radio_ = new MockRadio();

  comp.add_device("ABC123");
  auto *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  test::set_kind(*dev, DeviceType::HORIZONTAL_AWNING);
  // begin_tracking arms the deadline; then set_next_update simulates a hint-scheduled poll becoming due.
  uint32_t const now = esphome::millis();
  comp.poll_policy_.begin_tracking("ABC123", 0, now);
  comp.poll_policy_.set_next_update("ABC123", now);

  comp.loop();

  ASSERT_EQ(comp.op_queue_.size(), 1u) << "due settle polls should be queued by the main loop";
  EXPECT_EQ(comp.op_queue_.front().type, PendingOperationType::REQUEST_STATUS);
  EXPECT_EQ(comp.op_queue_.front().device_id, "ABC123");
  EXPECT_EQ(comp.poll_policy_.get_next_update("ABC123"), 0u) << "queued polls should clear their due timestamp";

  delete comp.radio_;
}

TEST(HubCore, QueueOperations) {
  TestableHubComponent comp;
  comp.node_id_[0] = 0xC0;
  comp.node_id_[1] = 0xFF;
  comp.node_id_[2] = 0xEE;
  static const uint8_t key[] = {0x5B, 0x8E, 0x21, 0xF7, 0x6C, 0x0A, 0x93, 0x4D,
                                0x18, 0xF5, 0xA2, 0xE9, 0xB3, 0x17, 0xC6, 0xD0};
  std::memcpy(comp.system_key_, key, AES_KEY_SIZE);
  comp.initialized_ = true;
  comp.radio_ = new MockRadio();

  // Initially empty
  EXPECT_TRUE(comp.op_queue_.empty()) << "pending operations should start empty";

  // Queue a position command
  comp.queue_set_device_position("ABC123", 50);
  EXPECT_EQ(comp.op_queue_.size(), 1u) << "should have one pending operation after queue_set_device_position";
  auto op = comp.op_queue_.front();
  EXPECT_EQ(op.type, PendingOperationType::SET_POSITION) << "operation type should be SET_POSITION";
  EXPECT_EQ(op.device_id, "ABC123") << "device ID should match queued device";
  EXPECT_EQ(op.position, 50u) << "position should be 50";

  // Queue a status request
  comp.queue_request_device_status("ABC123");
  EXPECT_EQ(comp.op_queue_.size(), 2u) << "should have two pending operations after queue_request_device_status";
  op = comp.op_queue_.back();
  EXPECT_EQ(op.type, PendingOperationType::REQUEST_STATUS) << "operation type should be REQUEST_STATUS";
  EXPECT_EQ(op.device_id, "ABC123") << "device ID should match queued device";

  // Dequeue in-place
  comp.process_pending_operation_();  // processes front
  EXPECT_EQ(comp.op_queue_.size(), 1u) << "should have one pending operation after processing first";
  op = comp.op_queue_.front();
  EXPECT_EQ(op.type, PendingOperationType::REQUEST_STATUS) << "remaining operation should be REQUEST_STATUS";

  delete comp.radio_;
}

TEST(HubCore, FormatPositionHelper) {
  EXPECT_STREQ(format_position(UNKNOWN_POSITION).c_str(), "unknown") << "UNKNOWN_POSITION should format as 'unknown'";
  EXPECT_STREQ(format_position(0.0f).c_str(), "0%") << "zero should format as '0%'";
  EXPECT_STREQ(format_position(50.0f).c_str(), "50%") << "fifty should format as '50%'";
  EXPECT_STREQ(format_position(100.0f).c_str(), "100%") << "hundred should format as '100%'";
  EXPECT_STREQ(format_position(37.5f).c_str(), "38%") << "37.5 should round to '38%'";
}

// ============================================================================
// Listen-before-talk (LBT) tests
// ============================================================================

namespace {

IoFrame make_simple_frame() {
  IoFrame f{};
  init_frame(f, true, true, false, false);
  uint8_t src[3] = {0xC0, 0xFF, 0xEE};
  uint8_t dst[3] = {0x9C, 0xA3, 0x9C};
  set_src(f, src);
  set_dst(f, dst);
  set_cmd(f, 0x30);
  return f;
}

}  // namespace

TEST(HubCore, LBT_ChannelClear_TransmitsImmediately) {
  test::TestableHub comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  radio.set_rssi_default(-100);  // below the default threshold

  IoFrame frame = make_simple_frame();
  EXPECT_TRUE(comp.transmit_frame_(frame, FREQ_CH2, TEST_LONG_PREAMBLE_BYTES));
  EXPECT_EQ(radio.get_send_count(), 1) << "should transmit once when channel is clear";
}

TEST(HubCore, LBT_ChannelBusy_BacksOffThenTransmits) {
  test::TestableHub comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;

  // First 3 reads: busy (-80 dBm), then clear (-100 dBm)
  radio.queue_rssi(-80);
  radio.queue_rssi(-80);
  radio.queue_rssi(-80);
  radio.set_rssi_default(-100);

  IoFrame frame = make_simple_frame();
  EXPECT_TRUE(comp.transmit_frame_(frame, FREQ_CH2, TEST_LONG_PREAMBLE_BYTES));
  EXPECT_EQ(radio.get_send_count(), 1) << "should still transmit after backoff";
}

TEST(HubCore, LBT_ChannelBusyAllRetries_TransmitsAnyway) {
  test::TestableHub comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;

  // All reads return busy — should still transmit after exhausting retries
  radio.set_rssi_default(-50);

  IoFrame frame = make_simple_frame();
  EXPECT_TRUE(comp.transmit_frame_(frame, FREQ_CH2, TEST_LONG_PREAMBLE_BYTES));
  EXPECT_EQ(radio.get_send_count(), 1) << "should transmit even if channel stays busy";
}

TEST(HubCore, LBT_ExactThreshold_IsConsideredClear) {
  test::TestableHub comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;

  // Exactly at the threshold is NOT clear (>=, not >)
  radio.set_rssi_default(CHANNEL_LIMIT_UNTIL_QUIET_LEVEL_DBM);

  IoFrame frame = make_simple_frame();
  EXPECT_TRUE(comp.transmit_frame_(frame, FREQ_CH2, TEST_LONG_PREAMBLE_BYTES));
  // The threshold is NOT below itself, so it retries all LBT_MAX_RETRIES times then transmits
  EXPECT_EQ(radio.get_send_count(), 1);
}

TEST(HubCore, LBT_JustBelowThreshold_TransmitsImmediately) {
  test::TestableHub comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;

  radio.set_rssi_default(CHANNEL_LIMIT_UNTIL_QUIET_LEVEL_DBM - 1);  // just below threshold

  IoFrame frame = make_simple_frame();
  EXPECT_TRUE(comp.transmit_frame_(frame, FREQ_CH2, TEST_LONG_PREAMBLE_BYTES));
  EXPECT_EQ(radio.get_send_count(), 1);
}

TEST(HubCore, LBT_ReadsTheChannelItTransmitsOn) {
  test::TestableHub comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  radio.change_frequency(FREQ_CH1);  // where an idle hop left the receiver

  IoFrame frame = make_simple_frame();
  ASSERT_TRUE(comp.transmit_frame_(frame, FREQ_CH2, TEST_LONG_PREAMBLE_BYTES));
  ASSERT_FALSE(radio.rssi_read_freqs().empty());
  EXPECT_EQ(radio.rssi_read_freqs().front(), FREQ_CH2)
      << "listen-before-talk must measure the channel the frame goes out on, not where an idle hop left the receiver";
}

// ============================================================================
// 1W transmitter wiring: the hub passes its own, live TuningConfig (ADR 0038)
// ============================================================================

TEST(HubCore, OneWaySendReadsTheHubsLiveTuningForAnAlwaysAliveIdentity) {
  // oneway_transmitter_'s constructor takes `&tuning_` (hub_core.h); this proves the wiring
  // actually reaches the radio, not just that it compiles. ALWAYS_ALIVE puts the start preamble on
  // every copy, so it is the class that can tell the hub's tuning apart from some other value.
  test::TestableHub comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  radio.set_rssi_default(-100);  // channel clear -- no LBT retries to complicate the tx count

  TuningConfig tuning{};
  tuning.start_preamble_ms = mock_preamble_ms(77);
  comp.set_tuning_config(tuning);

  OneWayControllerIdentity identity{};
  identity.id = "awning";
  const uint8_t node_id[NODE_ID_SIZE] = {0x11, 0x22, 0x33};
  memcpy(identity.node_id, node_id, NODE_ID_SIZE);
  memset(identity.system_key, 0x11, AES_KEY_SIZE);
  identity.io_device_type = DeviceType::VERTICAL_EXTERIOR_AWNING;
  identity.power_class = OneWayPowerClass::ALWAYS_ALIVE;
  comp.oneway_transmitter_.add_identity(identity);
  comp.oneway_transmitter_.setup();

  ASSERT_TRUE(comp.oneway_transmitter_.send_command("awning", CoverCommand::STOP));

  const auto &tx_configs = radio.get_tx_configs();
  ASSERT_EQ(tx_configs.size(), ONEWAY_BURST_REPEATS);
  for (const auto &tx_config : tx_configs)
    EXPECT_EQ(tx_config.preamble_len, 77) << "the hub's own live TuningConfig, not a default or a copy";
}

// ============================================================================
// Exchange-internal filtering tests (Issue #3)
// ============================================================================

TEST(HubCore, FilterExchangeInternal_ChallengeRequest) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_rx_test_component(comp, radio);

  // Construct a 0x3C challenge request frame (src=device, dst=some remote)
  IoFrame f{};
  init_frame(f, true, false, false, false);
  uint8_t src[3] = {0x05, 0x4E, 0x17};  // our registered device
  uint8_t dst[3] = {0x43, 0x44, 0xE3};  // some remote
  set_src(f, src);
  set_dst(f, dst);
  uint8_t challenge[6] = {0x0F, 0x76, 0x11, 0x69, 0x64, 0x9E};
  set_cmd(f, CMD_CHALLENGE_REQ, challenge, 6);

  RadioRxPacket pkt = make_rx_packet(f);
  ASSERT_GT(pkt.len, 0) << "frame should serialize";

  comp.process_received_packet_(pkt);

  // Should be silently filtered — no pending operations, no timeout
  EXPECT_TRUE(comp.op_queue_.empty()) << "0x3C should not trigger any operation";
  EXPECT_TRUE(comp.last_timeout_name_.empty()) << "0x3C should not schedule a timeout";
}

TEST(HubCore, FilterExchangeInternal_ChallengeResponse) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_rx_test_component(comp, radio);

  // Construct a 0x3D challenge response frame (src=remote, dst=device)
  IoFrame f{};
  init_frame(f, true, false, false, false);
  uint8_t src[3] = {0x43, 0x44, 0xE3};  // some remote
  uint8_t dst[3] = {0x05, 0x4E, 0x17};  // our registered device
  set_src(f, src);
  set_dst(f, dst);
  uint8_t hmac[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
  set_cmd(f, CMD_CHALLENGE_RESP, hmac, 6);

  RadioRxPacket pkt = make_rx_packet(f);
  ASSERT_GT(pkt.len, 0) << "frame should serialize";

  comp.process_received_packet_(pkt);

  // Should be silently filtered — no pending operations, no timeout
  EXPECT_TRUE(comp.op_queue_.empty()) << "0x3D should not trigger any operation";
  EXPECT_TRUE(comp.last_timeout_name_.empty()) << "0x3D should not schedule a timeout";
}

// ========================================================================================
// Background-poll deferral during 1W remote activity
// ========================================================================================
// The radio is half-duplex and an exchange blocks for 1-3 s. A press on a linked remote
// schedules a status poll, so dispatching that poll while the same remote is still
// transmitting would blind the hub to the rest of the press.

TEST(HubCore, LoopDefersQueuedPollWhileRemoteIsStillTransmitting) {
  TestableHubComponent comp;
  comp.initialized_ = true;
  comp.radio_ = new MockRadio();
  comp.add_device("ABC123");

  ASSERT_TRUE(comp.op_queue_.enqueue_request_status("ABC123"));
  comp.oneway_receiver_.note_activity(esphome::millis());

  EXPECT_TRUE(comp.defer_background_poll_()) << "a queued poll must yield during the remote's burst";
  comp.loop();
  EXPECT_EQ(comp.op_queue_.size(), 1u) << "the deferred poll stays queued rather than being dropped";

  delete comp.radio_;
}

TEST(HubCore, LoopDoesNotDeferQueuedPollWithoutRecentRemoteActivity) {
  TestableHubComponent comp;
  comp.initialized_ = true;
  comp.radio_ = new MockRadio();
  comp.add_device("ABC123");

  ASSERT_TRUE(comp.op_queue_.enqueue_request_status("ABC123"));
  ASSERT_EQ(comp.oneway_receiver_.last_activity_ms(), 0u) << "precondition: no 1W frame seen since boot";

  EXPECT_FALSE(comp.defer_background_poll_()) << "polls must dispatch normally when no remote is active";

  delete comp.radio_;
}

TEST(HubCore, LoopNeverDefersAUserCommandForRemoteActivity) {
  TestableHubComponent comp;
  comp.initialized_ = true;
  comp.radio_ = new MockRadio();
  comp.add_device("ABC123");

  comp.op_queue_.enqueue_device_command("ABC123", CoverCommand::STOP);
  comp.oneway_receiver_.note_activity(esphome::millis());

  EXPECT_FALSE(comp.defer_background_poll_())
      << "1W broadcasts carry no ownership marker, so a neighbour's remote must not delay a user command";

  delete comp.radio_;
}

TEST(HubCore, LoopReleasesQueuedPollAtTheDeferCapDespiteOngoingRemoteActivity) {
  TestableHubComponent comp;
  comp.initialized_ = true;
  comp.radio_ = new MockRadio();
  comp.add_device("ABC123");

  ASSERT_TRUE(comp.op_queue_.enqueue_request_status("ABC123"));
  // Burst "started" ONEWAY_POLL_DEFER_CAP_MS ago and a frame just arrived — without the cap this
  // would defer indefinitely as long as frames keep arriving inside the quiet period.
  // Frames 600 ms apart (inside the quiet period) from the burst's start up to now.
  const uint32_t now = esphome::millis();
  const uint32_t burst_start = now - ONEWAY_POLL_DEFER_CAP_MS;
  for (uint32_t t = burst_start; t <= now - 200; t += 600)
    comp.oneway_receiver_.note_activity(t);
  comp.oneway_receiver_.note_activity(now);

  EXPECT_FALSE(comp.defer_background_poll_())
      << "sustained 1W traffic must not starve a background poll past the defer cap";

  delete comp.radio_;
}

// ========================================================================================
// Key-extraction listen: loop()'s idle-hop branch listens for the responder's peer while the
// responder is mid-attempt (key_extraction_awaiting_reply_()) and runs the generic hop otherwise.
// The listen itself (session hold, then a three-channel scan) is tested in
// tests/hub/hub_key_extraction_test.cpp, where the responder's frames are at hand.
// ========================================================================================

TEST(HubCore, LoopDoesNotForceRetuneWhileKeyExtractionDisarmed) {
  TestableHubComponent comp;
  comp.initialized_ = true;
  auto *radio = new MockRadio();
  comp.radio_ = radio;
  radio->change_frequency(FREQ_CH1);
  radio->clear();

  ASSERT_EQ(comp.key_extraction_.key_extraction_ctx_.state, pairing_responder::ResponderState::DISARMED);
  ASSERT_FALSE(comp.key_extraction_awaiting_reply_());
  // maybe_hop() is purely time-gated (HOP_TIME_US since its own last_hop_us_); the host's
  // micros() stub is a single free-running counter shared by the whole test binary, so by the
  // time this test runs its value depends on how many micros()/millis() calls every earlier test
  // already made. Pin the gate closed explicitly rather than relying on "still early" being true.
  comp.exchange_engine_.reset_hop_timestamp();

  comp.loop();

  // With the dwell timer freshly reset, the generic path is expected to do nothing on this call --
  // which is exactly the point: unlike the responder listen, it does not retune just because the
  // radio happens to be elsewhere.
  EXPECT_TRUE(radio->freq_history().empty())
      << "while disarmed, loop() must run the generic (time-gated) hop scan, not the responder listen";

  delete comp.radio_;
}

TEST(HubCore, LoopDoesNotForceRetuneWhileKeyExtractionArmedIdle) {
  TestableHubComponent comp;
  comp.initialized_ = true;
  auto *radio = new MockRadio();
  comp.radio_ = radio;
  radio->change_frequency(FREQ_CH1);
  radio->clear();

  comp.key_extraction_.key_extraction_ctx_.state = pairing_responder::ResponderState::ARMED_IDLE;
  ASSERT_FALSE(comp.key_extraction_awaiting_reply_())
      << "ARMED_IDLE (no discovery request seen yet) must not itself trigger the responder listen -- see "
         "key_extraction_awaiting_reply_()'s doxygen for why that boundary is deliberate";
  comp.exchange_engine_.reset_hop_timestamp();  // Pin maybe_hop()'s dwell gate closed; see the
                                                // DISARMED test above for why this is needed.

  comp.loop();

  EXPECT_TRUE(radio->freq_history().empty()) << "while merely armed and idle, loop() must not run the responder listen";

  delete comp.radio_;
}

// ========================================================================================
// Idle scanning: a radio that scans the hop channels by itself (run_idle_scan() true) takes over
// from the host-side hop; the default keeps the host hopping.
// ========================================================================================

namespace {

/// A radio that reports scanning the hop channels by itself, counting the idle passes it was asked.
class SelfScanningRadio : public MockRadio {
 public:
  bool run_idle_scan() override {
    this->scan_calls++;
    return true;
  }
  int scan_calls{0};
};

/// Open maybe_hop()'s dwell gate: a full HOP_TIME_US since the last hop, on a manual clock.
void open_hop_gate(TestableHubComponent &comp) {
  comp.exchange_engine_.reset_hop_timestamp();
  esphome::test_clock::advance_us(HOP_TIME_US + 1);
}

}  // namespace

TEST(HubCore, LoopLeavesHoppingToARadioThatScansByItself) {
  esphome::test_clock::ManualClock clock;
  TestableHubComponent comp;
  comp.initialized_ = true;
  auto *radio = new SelfScanningRadio();
  comp.radio_ = radio;
  open_hop_gate(comp);

  comp.loop();

  EXPECT_EQ(radio->scan_calls, 1);
  EXPECT_TRUE(radio->freq_history().empty()) << "a self-scanning radio must not be hopped from the host";

  delete comp.radio_;
}

TEST(HubCore, LoopHopsFromTheHostByDefault) {
  esphome::test_clock::ManualClock clock;
  TestableHubComponent comp;
  comp.initialized_ = true;
  auto *radio = new MockRadio();
  comp.radio_ = radio;
  open_hop_gate(comp);

  comp.loop();

  EXPECT_EQ(radio->freq_history().size(), 1u) << "with the dwell served, the default radio is hopped from the host";

  delete comp.radio_;
}

// ========================================================================================
// Idle receive: the loop runs continuously while the radio listens, so the idle hop keeps its
// 2.7 ms dwell instead of one hop per ESPHome loop interval (ADR 0086).
// ========================================================================================

namespace {

/// The request counter is process-wide and a destroyed hub never releases its request, so each test
/// starts from zero and releases its own hub's request when it ends.
struct IdleLoopGuard {
  explicit IdleLoopGuard(TestableHubComponent &comp) : comp_(comp) {
    esphome::HighFrequencyLoopRequester::test_reset();
  }
  ~IdleLoopGuard() { comp_.idle_loop_.stop(); }
  TestableHubComponent &comp_;
};

/// A radio that reports a frame arriving until told otherwise.
class ReceivingRadio : public MockRadio {
 public:
  bool reception_in_progress() override { return this->receiving; }
  bool receiving{true};
};

/// Drive the hub for @p duration_us the way ESPHome's Application::loop() does: the component phase
/// runs on every 0.5 ms tick while a high-frequency loop is requested, otherwise once per default
/// loop interval (16 ms). So the hop rate a test sees follows the hub's own request, not the test.
void run_application_for(TestableHubComponent &comp, uint32_t duration_us) {
  constexpr uint32_t kTickUs = 500;
  constexpr uint32_t kLoopIntervalUs = 16000;
  uint32_t since_phase_us = kLoopIntervalUs;
  for (uint32_t elapsed_us = 0; elapsed_us < duration_us; elapsed_us += kTickUs) {
    esphome::test_clock::advance_us(kTickUs);
    since_phase_us += kTickUs;
    if (esphome::HighFrequencyLoopRequester::is_high_frequency() || since_phase_us >= kLoopIntervalUs) {
      comp.loop();
      since_phase_us = 0;
    }
  }
}

}  // namespace

TEST(HubCore, LoopRequestsAContinuousLoopOnceTheRadioIsSetUp) {
  TestableHubComponent comp;
  IdleLoopGuard guard(comp);
  comp.initialized_ = true;
  comp.attach_radio(new MockRadio());
  ASSERT_FALSE(esphome::HighFrequencyLoopRequester::is_high_frequency());

  comp.loop();

  EXPECT_TRUE(esphome::HighFrequencyLoopRequester::is_high_frequency());
  delete comp.radio_;
}

// A radio that starts healthy and states no firmware never changes its state, so it never notifies: the end of
// setup itself marks the radio state for the first loop() pass, or the idle receiver would never ask for the
// continuous loop and no entity would see the start state.
TEST(HubCore, TheFirstLoopAfterSetupActsOnTheRadioStartStateWithoutANotification) {
  TestableHubComponent comp;
  IdleLoopGuard guard(comp);
  MockRadio radio;
  comp.radio_ = &radio;  // no listener and no flag: only start_initialized_radio_() may mark the state
  size_t callbacks = 0;
  comp.add_radio_state_callback([&callbacks] { callbacks++; });

  comp.start_initialized_radio_("Mock");
  ASSERT_TRUE(comp.initialized_);
  comp.loop();
  comp.loop();

  EXPECT_TRUE(esphome::HighFrequencyLoopRequester::is_high_frequency());
  EXPECT_EQ(callbacks, 1u) << "once at start, not on every pass";
  comp.radio_ = nullptr;
}

TEST(HubCore, LoopDoesNotRequestAContinuousLoopBeforeSetupFinished) {
  TestableHubComponent comp;
  IdleLoopGuard guard(comp);

  comp.loop();

  EXPECT_FALSE(esphome::HighFrequencyLoopRequester::is_high_frequency());
}

TEST(HubCore, LoopReleasesTheContinuousLoopWhenTheRadioFails) {
  TestableHubComponent comp;
  IdleLoopGuard guard(comp);
  comp.initialized_ = true;
  auto *radio = new LatchingRadio();
  comp.attach_radio(radio);
  comp.loop();
  ASSERT_TRUE(esphome::HighFrequencyLoopRequester::is_high_frequency()) << "healthy radio holds the request";

  radio->latch("BUSY timeout");
  comp.loop();

  EXPECT_FALSE(esphome::HighFrequencyLoopRequester::is_high_frequency());
  delete comp.radio_;
}

TEST(HubCore, IdleReceiverVisitsEveryChannelForTheProtocolDwellOverASecond) {
  esphome::test_clock::ManualClock clock;
  TestableHubComponent comp;
  IdleLoopGuard guard(comp);
  comp.initialized_ = true;
  auto *radio = new MockRadio();
  comp.attach_radio(radio);
  radio->change_frequency(FREQ_CH1);
  radio->clear();
  comp.exchange_engine_.reset_hop_timestamp();

  run_application_for(comp, 1000000);

  int hops[3] = {0, 0, 0};
  for (const uint32_t freq : radio->freq_history()) {
    if (freq == FREQ_CH1)
      hops[0]++;
    else if (freq == FREQ_CH2)
      hops[1]++;
    else if (freq == FREQ_CH3)
      hops[2]++;
  }
  // A hop needs the dwell to have elapsed, so with 0.5 ms passes it comes every 3.0 ms: about 333 a
  // second, a third on each channel. Without the request the pass, and so the hop, comes every
  // 16 ms: about 62 a second.
  const int total = hops[0] + hops[1] + hops[2];
  EXPECT_GE(total, 300);
  EXPECT_LE(total, 1000000 / HOP_TIME_US + 1);
  for (const int count : hops)
    EXPECT_NEAR(count, total / 3, 2) << "every channel gets the same share of the scan";

  delete comp.radio_;
}

TEST(HubCore, IdleReceiverHoldsItsChannelWhileAFrameIsArriving) {
  esphome::test_clock::ManualClock clock;
  TestableHubComponent comp;
  IdleLoopGuard guard(comp);
  comp.initialized_ = true;
  auto *radio = new ReceivingRadio();
  comp.radio_ = radio;
  radio->clear();
  comp.exchange_engine_.reset_hop_timestamp();

  run_application_for(comp, 100000);
  EXPECT_TRUE(radio->freq_history().empty()) << "a reception in progress must keep the channel";

  radio->receiving = false;
  esphome::test_clock::advance_us(500);
  comp.loop();
  EXPECT_EQ(radio->freq_history().size(), 1u) << "the overdue hop happens on the first pass after the frame";

  delete comp.radio_;
}

/// The responder listen is a plain deadline (key_extraction_hold_deadline_ms_), deliberately decoupled
/// from key_extraction_ctx_.state: letting the hold lapse must NOT touch state. See
/// HubKeyExtraction.LateKeyTransferAfterHoldExpiryStillCompletesExtraction
/// (tests/hub/hub_key_extraction_test.cpp) for the end-to-end proof that a real hub's frame arriving
/// after this expiry is still accepted.
TEST(HubCore, KeyExtractionHoldExpiresAfterInactivityWithoutTouchingState) {
  TestableHubComponent comp;
  comp.initialized_ = true;
  auto *radio = new MockRadio();
  comp.radio_ = radio;

  comp.key_extraction_.key_extraction_ctx_.state = pairing_responder::ResponderState::SENT_CHALLENGE;
  comp.key_extraction_.key_extraction_hold_deadline_ms_ = esphome::millis() + 5000;
  ASSERT_TRUE(comp.key_extraction_awaiting_reply_());

  // The peer goes silent: no further 0x28/0x2C/0x31 progress pushes the deadline out again, so it
  // lapses on its own -- nothing calls back or fires when this happens, it is a plain timestamp
  // check consulted on demand.
  comp.key_extraction_.key_extraction_hold_deadline_ms_ = 0;

  EXPECT_FALSE(comp.key_extraction_awaiting_reply_()) << "the hold must release once the deadline has passed";
  EXPECT_EQ(comp.key_extraction_.key_extraction_ctx_.state, pairing_responder::ResponderState::SENT_CHALLENGE)
      << "a lapsed hold must NOT reset key_extraction_ctx_.state -- doing so would silently discard "
         "live protocol progress if the hub's real reply arrived just after expiry (see the "
         "end-to-end regression test in hub_key_extraction_test.cpp)";

  // With the hold released, loop() must go back to the ordinary (time-gated) idle-hop path rather
  // than force-retuning to CH2 -- the same distinguishing check as
  // LoopDoesNotForceRetuneWhileKeyExtractionArmedIdle above (see that test for why the dwell gate
  // needs pinning explicitly rather than relying on the shared host micros() counter being fresh).
  radio->change_frequency(FREQ_CH1);
  radio->clear();
  comp.exchange_engine_.reset_hop_timestamp();
  comp.loop();
  EXPECT_TRUE(radio->freq_history().empty()) << "loop() must not hold a channel once the hold has expired";

  delete comp.radio_;
}

TEST(HubCore, LoopDefersQueuedPollWhileKeyExtractionAwaitingReply) {
  TestableHubComponent comp;
  comp.initialized_ = true;
  comp.radio_ = new MockRadio();
  comp.add_device("ABC123");

  ASSERT_TRUE(comp.op_queue_.enqueue_request_status("ABC123"));
  comp.key_extraction_.key_extraction_ctx_.state = pairing_responder::ResponderState::SENT_CHALLENGE;
  comp.key_extraction_.key_extraction_hold_deadline_ms_ = esphome::millis() + 5000;
  ASSERT_EQ(comp.oneway_receiver_.last_activity_ms(), 0u) << "precondition: this is not the 1W defer path";

  EXPECT_TRUE(comp.defer_background_poll_())
      << "a queued background poll must yield while a key-extraction attempt is mid-flight -- a "
         "blocking exchange would swallow the very 0x32 the responder listen exists to catch";
  comp.loop();
  EXPECT_EQ(comp.op_queue_.size(), 1u) << "the deferred poll stays queued rather than being dropped";

  delete comp.radio_;
}

TEST(HubCore, LoopNeverDefersAUserCommandForKeyExtraction) {
  TestableHubComponent comp;
  comp.initialized_ = true;
  comp.radio_ = new MockRadio();
  comp.add_device("ABC123");

  comp.op_queue_.enqueue_device_command("ABC123", CoverCommand::STOP);
  comp.key_extraction_.key_extraction_ctx_.state = pairing_responder::ResponderState::SENT_CHALLENGE;
  comp.key_extraction_.key_extraction_hold_deadline_ms_ = esphome::millis() + 5000;

  EXPECT_FALSE(comp.defer_background_poll_())
      << "only background polls yield for key extraction, same as the 1W rule -- a user command "
         "must dispatch regardless";

  delete comp.radio_;
}

TEST(HubCore, RemoteActivityTimestampIsRecordedEvenForSuppressedRepeats) {
  // A duplicate frame still means the remote is transmitting, so the quiet period must extend
  // across the whole burst rather than only its first frame.
  esphome::test_clock::ManualClock clock;
  RxTestableComponent comp;
  MockRadio radio;
  setup_rx_test_component(comp, radio);

  IoFrame f{};
  init_frame(f, /*is_2w=*/false, /*start=*/true, /*end=*/true, /*low_power=*/false);
  const uint8_t broadcast_roller[NODE_ID_SIZE] = {0x00, 0x00, 0xBF};
  const uint8_t remote_id[NODE_ID_SIZE] = {0xAA, 0xBB, 0xCC};
  set_dst(f, broadcast_roller);
  set_src(f, remote_id);
  const uint8_t payload[4] = {ORIGINATOR_USER_REMOTE, 0x41, 0xC8, 0x00};
  set_cmd(f, CMD_EXECUTE, payload, sizeof(payload));

  RadioRxPacket pkt = make_rx_packet(f);
  comp.process_received_packet_(pkt);
  const uint32_t after_first = comp.oneway_receiver_.last_activity_ms();
  ASSERT_NE(after_first, 0u) << "the first frame must record activity";

  esphome::test_clock::advance_us(300 * 1000);
  comp.process_received_packet_(pkt);  // suppressed as a burst repeat
  EXPECT_EQ(comp.oneway_receiver_.last_activity_ms(), after_first + 300)
      << "activity is recorded before the dedup check, so repeats keep the radio reserved";
}

TEST(HubCore, APairingGestureIsRememberedWithTheCaptureRssi) {
  // The receive path hands the radio's capture RSSI to the one-way receiver, so a later
  // PairingEngine::discover_and_pair() attempt can report how strongly the PROG press was heard.
  esphome::test_clock::ManualClock clock(50000);
  RxTestableComponent comp;
  MockRadio radio;
  setup_rx_test_component(comp, radio);

  IoFrame f{};
  init_frame(f, /*is_2w=*/false, /*start=*/true, /*end=*/true, /*low_power=*/false);
  const uint8_t remote_id[NODE_ID_SIZE] = {0xAA, 0xBB, 0xCC};
  set_dst(f, BROADCAST_DISCOVER_ALT);
  set_src(f, remote_id);
  set_cmd(f, CMD_WRITE_PRIVATE, nullptr, 0);

  radio.set_last_capture_rssi(-71);
  RadioRxPacket pkt = make_rx_packet(f);
  comp.process_received_packet_(pkt);

  const RecentOneWayPairingSighting &sighting = comp.oneway_receiver_.recent_pairing_sighting();
  EXPECT_EQ(sighting.seen_ms, 50000u);
  EXPECT_EQ(sighting.rssi, -71);
  EXPECT_EQ(memcmp(sighting.src, remote_id, NODE_ID_SIZE), 0);
}
