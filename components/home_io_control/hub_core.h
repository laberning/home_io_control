#pragma once

/// @file hub_core.h
/// @brief IO-Homecontrol ESPHome component — protocol controller.
/// @ingroup hioc_hub
///
/// This component manages the IO-Homecontrol 2W protocol: sending commands,
/// receiving responses with automatic authentication, device discovery/pairing,
/// and device state tracking. Radio hardware is delegated to a RadioDriver
/// implementation (SX1276, SX1262, etc.).
///
/// SPI configuration: MSB first, CPOL=0, CPHA=0 (Mode 0), 8 MHz clock.
/// The component inherits SPIDevice and implements SpiAccess to bridge
/// the ESPHome SPI framework to the radio driver.
///
/// Architecture notes:
///   - setup() initializes radio, waits for YAML-driven device registration, and enters RX mode.
///   - loop() drains the OperationQueue collaborator (serializes all radio work).
///   - All outbound commands go through send_and_receive_, a thin wrapper around
///     ExchangeEngine which owns retry, timing, and challenge-response auth.
///   - Inbound frames are processed in process_received_packet_ and may trigger
///     inbound authentication (ExchangeEngine::authenticate_request) if the device proves itself.
///   - DeviceRegistry and its callbacks provide fan-out to platform entities
///     (covers/lights/switches/locks); StatusPollPolicy schedules follow-up polls;
///     PairingEngine owns pairing; ManagementActions owns the rename/identify/force-open
///     hub-level Home Assistant actions.

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/components/spi/spi.h"
#include "proto_codecs.h"
#include "proto_device_kinds.h"
#include "proto_device_readings.h"
#include "proto_frame.h"
#include "proto_heater_clock.h"
#include "proto_heating.h"
#include "proto_heating_profiles.h"
#include "radio_interface.h"
#include "tuning_config.h"
#include "hub_exchange.h"
#include "decisions_oneway.h"
#include "decisions_attempts.h"
#include "decisions_automation_lock.h"
#include "decisions_status.h"
#include "hub_pairing.h"
#include "device_registry.h"
#include "status_poll_policy.h"
#include "periodic_poll_policy.h"
#include "operation_queue.h"
#include "exchange_engine.h"
#include "pairing_engine.h"
#include "hub_events.h"
#include "management_actions.h"
#include "native_api_link.h"
#include "heater_controller.h"
#include "transfer_reader.h"
#include "hub_ports.h"
#include "key_extraction_responder.h"
#include "oneway_controller.h"
#include "oneway_transmitter.h"
#include "oneway_key_adoption.h"
#include "oneway_receiver.h"
#include "overheard_frame_observer.h"
#include "device_event_log.h"
// lr1121_firmware_update_controller.h forward-declares FlashDecision / BootloaderUpgradePath /
// Lr1121FirmwareUpdater so lr1121_firmware_decisions.h and radio_lr1121_firmware_updater.h are
// NOT pulled into hub_core.h — that header weight stays in the collaborator's .cpp alone.
#include "lr1121_firmware_update_controller.h"
#include "bridge_firmware_update_controller.h"
#ifdef IOHOME_BRIDGE_FIRMWARE_UPDATE
#include "bridge_firmware_image.h"  // generated: the carried image
#endif
#ifdef IOHOME_BRIDLE
#include "uart_byte_stream.h"
#endif
#include <map>
#include <optional>
#include <set>
#include <span>
#include <vector>
#include <functional>

namespace esphome {
namespace home_io_control {

inline constexpr uint8_t DEFAULT_TX_POWER_DBM = 17;       ///< Default TX power used unless YAML overrides it.
inline constexpr uint8_t DEFAULT_PA_PIN_PA_BOOST = 0x80;  ///< SX1276 PA_CONFIG selector for the PA_BOOST output path.
inline constexpr uint8_t DEFAULT_TCXO_VOLTAGE_SETTING_1P8V = 0x02;  ///< 0-based TCXO voltage code for 1.8 V,
                                                                    ///< passed verbatim to the SX1262/LR1121 chip.
inline constexpr size_t POSITION_TEXT_BUFFER_SIZE = 16;  ///< Buffer for formatted position strings such as "100%".

#ifdef IOHOME_LR1121_FIRMWARE_UPDATE
/// Max value representable by Component::warn_if_blocking_over_ (a centisecond uint8_t, ~2550 ms
/// ceiling). Raised for a flash excursion so the log fills with progress output rather than
/// component-blocking warnings — a flash still runs far longer than 2550 ms, so this reduces
/// warning spam, it cannot eliminate it. Lives here rather than in the collaborator because
/// warn_if_blocking_over_ is protected on ESPHome's Component and only the initializer-list lambda
/// below legitimately writes it.
inline constexpr uint8_t LR1121_FLASH_WARN_BLOCKING_MAX_CS = 255;
#endif

/// @brief How long after a pairing attempt ends a Discover & Pair press counts as made during it.
///
/// Pairing blocks loop() for up to about 20 s, so a press made meanwhile is handled a few milliseconds
/// after the attempt ends (issue #165: the queued second attempt found nothing, the radiator had left
/// its pairing mode). A press a person makes after reading the result comes seconds later.
static constexpr uint32_t PAIRING_STALE_PRESS_MS = 1000;

// ============================================================================
// Main Component
// ============================================================================

/// The main IO-Homecontrol component. Manages the protocol layer and delegates
/// radio operations to a RadioDriver instance.
///
/// Inherits SPIDevice so that ESPHome's Python codegen can configure SPI pins.
/// Implements SpiAccess to provide the radio driver with SPI bus access.
/// Implements the three entity ports of hub_ports.h (HubDevicePort, HubHeatingPort, HubControlPort): the
/// entity platforms reach the hub only through them.
/// @ingroup hioc_hub
class IOHomeControlComponent : public Component,
                               public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_LOW,
                                                     spi::CLOCK_PHASE_LEADING, spi::DATA_RATE_8MHZ>,
                               public SpiAccess,
                               public HubDevicePort,
                               public HubHeatingPort,
                               public HubControlPort,
                               public OverheardFrameObserver,
                               public RadioStateListener {
 public:
  /// Initialize ExchangeEngine, PairingEngine, and ManagementActions with double-pointer/
  /// reference indirection so that test assignments (`comp.radio_ = &mock`) propagate
  /// through all collaborators without calling setup().
  IOHomeControlComponent()
      : exchange_engine_(&radio_, node_id_, system_key_, &tuning_),
        pairing_engine_(&radio_, node_id_, system_key_, &tuning_, exchange_engine_, registry_, pairing_telemetry_,
                        oneway_receiver_.recent_pairing_sighting()),
        management_actions_(node_id_, system_key_, &tuning_, exchange_engine_, registry_, &initialized_, hub_events_,
                            this->make_management_actions_hub_()),
        native_api_link_(management_actions_, hub_events_),
        heater_controller_(node_id_, &initialized_, &radio_, registry_, poll_policy_, exchange_engine_,
                           this->make_heater_controller_hub_()),
        transfer_reader_(node_id_, TRANSFER_RECIPES, this->make_transfer_reader_hub_()),
        // Capturing `this` is safe here: the callback is only ever invoked from send_burst(),
        // long after construction. It injects the *ability* to transmit rather than a reference
        // to whichever collaborator currently owns the radio. `&tuning_` is read per burst
        // (never cached), same pattern as exchange_engine_ above, so a live change to
        // `start_preamble_ms` or `low_power_wake_ms` takes effect on the next 1W command without a
        // reboot.
        oneway_transmitter_([this](const IoFrame &frame, uint32_t freq,
                                   uint16_t preamble) { return this->transmit_frame_(frame, freq, preamble); },
                            &tuning_, [this](float ms) { return this->exchange_engine_.preamble_bytes_for_ms(ms); }),
        // set_timeout() is protected on the real ESPHome Component (only public in the host stub),
        // so a lambda defined here — with protected access — is the one legitimate caller. See
        // oneway_key_adoption.h's NamedTimeoutFn.
        oneway_key_adoption_([this](const char *name, uint32_t delay_ms, std::function<void()> cb) {
          this->set_timeout(name, delay_ms, std::move(cb));
        }),
        key_extraction_(
            node_id_, &radio_, &tuning_, registry_,
            [this](const IoFrame &frame, uint32_t freq, uint16_t preamble) {
              return this->transmit_frame_(frame, freq, preamble);
            },
            [this](const char *name, uint32_t delay_ms, std::function<void()> cb) {
              this->set_timeout(name, delay_ms, std::move(cb));
            })
#ifdef IOHOME_BRIDGE_FIRMWARE_UPDATE
        ,
        bridge_firmware_update_(make_bridge_firmware_update_hub_(), BRIDGE_FIRMWARE_IMAGE, BRIDGE_FIRMWARE_IMAGE_SIZE,
                                BRIDGE_FIRMWARE_IMAGE_VERSION)
#endif
#ifdef IOHOME_LR1121_FIRMWARE_UPDATE
        // Guarded initializer for the guarded member. `busy_`/`warn_if_blocking_over_` are
        // protected: the busy pointer is taken here, and the lambda — with protected access — is
        // the one legitimate writer of warn_if_blocking_over_. `this` doubles as SpiAccess* and as
        // the self key for App.scheduler.set_timeout(), never to reach a protected member.
        ,
        lr1121_firmware_update_(
            &radio_, this, &rst_pin_, &busy_pin_, &busy_,
            [this]() { this->warn_if_blocking_over_ = LR1121_FLASH_WARN_BLOCKING_MAX_CS; }, this,
            [this](bool success, const std::string &message) {
              this->publish_firmware_update_result_(ACTION_UPDATE_LR1121_FIRMWARE, success, message);
            })
#endif
  {
    // The hub only supplies what it knows about a target; the engine draws its own decisions from
    // it (the wake belief and the re-send of an unconfirmed movement command). Installed here
    // rather than in setup() so a component that never runs setup() (the host tests) is wired
    // exactly like production.
    this->exchange_engine_.set_target_evidence_provider([this](const uint8_t *dst, decisions::TargetEvidence &out) {
      const IoDevice *dev = this->registry_.get(node_id_to_string(dst));
      if (dev == nullptr)
        return false;
      out = decisions::target_evidence(*dev);
      return true;
    });
    this->exchange_engine_.set_device_key_provider([this](const uint8_t *node) -> const uint8_t * {
      const IoDevice *dev = this->registry_.get(node_id_to_string(node));
      return dev != nullptr && dev->has_system_key ? dev->system_key : nullptr;
    });
    this->exchange_engine_.set_wake_evidence_spent_handler([this](const uint8_t *dst) {
      if (IoDevice *dev = this->registry_.get(node_id_to_string(dst)); dev != nullptr)
        clear_moving_evidence(*dev);
    });
    this->exchange_engine_.set_overheard_frame_observer(this);
    // Requests keep their channels away from the hub's own Wi-Fi channel (ADR 0132); 0 without Wi-Fi.
    this->exchange_engine_.set_avoid_frequency_provider([]() { return wifi_centre_hz(); });
    // Channel access draws its channels and back-offs from ESPHome's random source (a settable value
    // in the host tests, like the poll jitter).
    this->exchange_engine_.set_random_source([]() { return random_uint32(); });
  }

  /// @brief Result payload used by hub-level management actions such as rename.
  /// Alias of the standalone esphome::home_io_control::ManagementActionResult struct so that
  /// callers using the nested name IOHomeControlComponent::ManagementActionResult continue to work.
  using ManagementActionResult = esphome::home_io_control::ManagementActionResult;

  /// OverheardFrameObserver: keep a 1W frame an exchange wait ignored as unrelated, for
  /// drain_overheard_oneway_frames_() once the exchange has ended. A two-way frame is not kept.
  void on_overheard_frame(const IoFrame &frame, const RadioRxPacket &packet, int16_t rssi_dbm, uint32_t now) override;

  /// @brief Initialize hardware (radio and device registry).
  void setup() override;
  /// @brief Main loop: process pending operations and drive radio state machine.
  void loop() override;
  /// @brief Dump configuration and radio debug info to the log.
  void dump_config() override;
  /// @brief Get setup priority (HARDWARE to initialize early).
  /// @return setup_priority::HARDWARE.
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::HARDWARE; }

  // --- SpiAccess implementation (delegates to SPIDevice) ---
  /// @brief Enable the SPI bus.
  void spi_enable() override { this->enable(); }
  /// @brief Disable the SPI bus.
  void spi_disable() override { this->disable(); }
  /// @brief Transfer one byte full‑duplex.
  /// @param data Byte to send.
  /// @return Received byte.
  uint8_t spi_transfer(uint8_t data) override { return this->transfer_byte(data); }
  /// @brief Write one byte (MOSI only).
  /// @param data Byte to send.
  void spi_write(uint8_t data) override { this->write_byte(data); }
  /// @brief Read one byte (MISO only).
  /// @return Received byte.
  uint8_t spi_read() override { return this->read_byte(); }

  /// @brief Suspend the hub's normal loop (packet processing, hopping, polling).
  /// Used by loopback test configs to take exclusive control of the radio.
  void set_radio_test_mode(bool active) { this->radio_test_mode_ = active; }

  /// @brief Get the underlying radio driver (for diagnostics and test tooling).
  [[nodiscard]] RadioDriver *get_radio() const { return this->radio_; }

  // --- YAML configuration setters (called by generated code) ---
  /// Set the radio reset pin.
  void set_rst_pin(InternalGPIOPin *pin) { this->rst_pin_ = pin; }
  /// Set the DIO0 interrupt pin (SX1276).
  void set_dio0_pin(InternalGPIOPin *pin) { this->dio0_pin_ = pin; }
  /// Set the DIO4 preamble‑detect pin (SX1276, optional).
  void set_dio4_pin(InternalGPIOPin *pin) { this->dio4_pin_ = pin; }
  /// Set the DIO1 interrupt pin (SX1262; also carries the LR1121's DIO9 IRQ line).
  void set_dio1_pin(InternalGPIOPin *pin) { this->dio1_pin_ = pin; }
  /// Set the BUSY pin (SX1262/LR1121).
  void set_busy_pin(InternalGPIOPin *pin) { this->busy_pin_ = pin; }
  /// Set the front‑end module enable pin.
  void set_fem_en_pin(InternalGPIOPin *pin) { this->fem_en_pin_ = pin; }
  /// Set the VFEM power pin.
  void set_vfem_pin(InternalGPIOPin *pin) { this->vfem_pin_ = pin; }
  /// Set the FEM PA switch pin.
  void set_fem_pa_pin(InternalGPIOPin *pin) { this->fem_pa_pin_ = pin; }
  /// Set which FEM part fem_pa_pin is wired to (`fem:` in YAML) — selects whether the SX1262
  /// driver drives that pin per-transmission (GC1109/KCT8103L/XY16P35) or leaves it static-HIGH
  /// (NONE, the legacy raw-pin behaviour).
  void set_fem_profile(FemProfile profile) { this->fem_profile_ = profile; }
  /// Set the controller's node ID (hex string).
  void set_node_id(const std::string &id) { this->node_id_str_ = id; }
  /// Set the system key (hex string).
  void set_system_key(const std::string &key) { this->system_key_str_ = key; }
  /// Set transmit power (dBm).
  void set_tx_power(uint8_t power) { this->tx_power_ = power; }
  /// Set PA boost pin configuration.
  void set_pa_pin(uint8_t pa_pin) { this->pa_pin_ = pa_pin; }
  /// @brief Hand the hub the time source a heater's clock is set from (`time_id:` in YAML).
  /// @details A template over the clock type so that no component file includes ESPHome's time component or names
  ///          `time::`: the generated `main.cpp`, which includes it, instantiates this with the `time:` entry, and a
  ///          build without one compiles unchanged (ADR 0144). The clock needs `now()` returning a time with
  ///          `is_valid()`, `year`, `month`, `day_of_month`, `hour`, `minute` and `second` in local time, as ESPHome's
  ///          `RealTimeClock` does. Only a heater that asked (HubHeatingPort::enable_clock_sync()) uses it.
  /// @param clock The time source; must outlive the hub.
  template<typename Clock> void set_time_source(Clock *clock) {
    this->time_source_ = [clock]() -> std::optional<HeaterClock> {
      const auto now = clock->now();
      if (!now.is_valid())
        return std::nullopt;
      return HeaterClock{.year = static_cast<uint16_t>(now.year),
                         .month = static_cast<uint8_t>(now.month),
                         .day = static_cast<uint8_t>(now.day_of_month),
                         .hour = static_cast<uint8_t>(now.hour),
                         .minute = static_cast<uint8_t>(now.minute),
                         .second = static_cast<uint8_t>(now.second)};
    };
  }
#ifdef IOHOME_BRIDLE
  /// Attach the UART bus a `radio_type: bridle` co-processor is reached over (`uart_id:` in YAML).
  void set_uart_parent(uart::UARTComponent *parent) { this->uart_stream_.set_uart_parent(parent); }
  /// Set the requested TX power in dBm, which may be negative; leaving it unset asks the co-processor's
  /// radio for its own maximum (`radio_type: bridle` only).
  void set_tx_power_dbm(int8_t power) { this->bridle_tx_power_dbm_ = power; }
  /// Log every Bridle message as a trace line (`bridle_trace:` in YAML).
  void set_bridle_trace(bool enabled) { this->bridle_trace_ = enabled; }
  /// Set the band the co-processor is asked for, "io_2g4" or "io_868" (`bridle_band:` in YAML).
  void set_bridle_band(const std::string &band) { this->bridle_band_ = band; }
#endif
  /// Set radio type ("sx1276", "sx1262", "lr1121" or "bridle"); required by the YAML schema.
  void set_radio_type(const std::string &type) { this->radio_type_ = type; }
  /// Set the SX1262/LR1121 TCXO control-voltage code (0-based, `TCXO_VOLTAGE_OPTIONS` in
  /// `hub_validators.py`: `1_6V`=0x00 .. `3_3V`=0x07), or `TCXO_VOLTAGE_NONE` (0xFF) for a board with a
  /// bare crystal and no DIO3-controlled TCXO.
  void set_tcxo_voltage(uint8_t voltage) { this->tcxo_voltage_ = voltage; }

  /// Apply the tuning configuration generated from YAML / UI entities.
  void set_tuning_config(const TuningConfig &config) { this->tuning_ = config; }
  /// Receive a numeric tuning update from a HA `number` entity.
  /// @return false when the radio cannot carry the value (RadioDriver::accepts_tuning()): the previous value stays.
  bool update_tuning_number(const std::string &name, float value);
  /// Receive a select tuning update from a HA `select` entity.
  void update_tuning_select(const std::string &name, const std::string &value);
  /// Current value of a numeric tuning parameter, used to seed a HA `number` entity on boot.
  /// @param name YAML key of the parameter.
  /// @return Current value, or 0 for an unknown key.
  [[nodiscard]] float get_tuning_number_value(const std::string &name) const;
  /// Current option string of a select tuning parameter, used to seed a HA `select` entity on boot.
  /// @param name YAML key of the parameter.
  /// @return Current value formatted as its YAML option string, or empty for an unknown key.
  [[nodiscard]] std::string get_tuning_select_value(const std::string &name) const;

  /// @brief Render a device's "last commanded by" string, resolving this hub's own node ID.
  ///
  /// Thin wrapper over detail::describe_last_commander() (entity_helpers.h); exists because the
  /// hub's node ID is not reachable from a companion entity.
  /// @param dev Device record to read.
  /// @return See detail::describe_last_commander().
  [[nodiscard]] std::string describe_last_commander(const IoDevice &dev) const override;

  /// Declare that a remote (identified by its node ID) controls a registered device.
  /// When activity from this remote is overheard, a status poll is scheduled for the device.
  /// This is needed for 1W remotes whose destination address differs from the device's 2W ID.
  /// @param remote_id Node ID of the remote control.
  /// @param device_id Node ID of the device it controls.
  void add_linked_remote(const std::string &remote_id, const std::string &device_id) {
    this->registry_.add_linked_remote(remote_id, device_id);
  }

  /// Declare that a one-way identity drives a registered device (`drives:`, ADR 0116): after each command
  /// the hub transmits as that identity, the device follows it like a press of a linked remote.
  /// Stored with the remote links under the identity's own address, which is the source address of its
  /// frames, so the follow-up finds it through the same lookup as a remote heard on the air.
  /// @param identity_node_id Node ID of the identity (6 hex characters).
  /// @param device_id Node ID of the device it drives.
  void add_oneway_driven_device(const std::string &identity_node_id, const std::string &device_id) {
    this->registry_.add_linked_remote(identity_node_id, device_id);
  }

  /// Declare that a device class's typed 1W broadcasts (e.g. "all awnings") also apply to
  /// @p device_id, matching how 1W remotes address a device class rather than a single node.
  /// @param type      Device class the broadcast targets.
  /// @param device_id Node ID of the device to add to that class.
  void add_linked_remote_class(DeviceType type, const std::string &device_id) {
    this->registry_.add_linked_remote_class(type, device_id);
  }

  /// Set an optimistic target position ahead of a confirming poll/response, and notify.
  /// No-op when the device is unknown or has `optimistic_state == false`. See
  /// DeviceRegistry::apply_optimistic_target() for the full contract.
  /// Part of HubDevicePort; platform tests drive the entity against a port double instead.
  /// @param device_id Target device ID.
  /// @param target_io_position Target position in IO units (0=open, 100=closed).
  /// @return true if the optimistic state was applied.
  bool apply_optimistic_target(const std::string &device_id, float target_io_position) override {
    return this->registry_.apply_optimistic_target(device_id, target_io_position);
  }

  /// Predict that a device has stopped (e.g. on STOP), and notify.
  /// No-op when the device is unknown or has `optimistic_state == false`. See
  /// DeviceRegistry::apply_optimistic_stop() for why this records a prediction rather than a clear.
  /// Restorable: if the STOP then fails, the movement prediction it replaced comes back.
  /// Part of HubDevicePort; platform tests drive the entity against a port double instead.
  /// @param device_id Target device ID.
  /// @return true if the optimistic stop was applied.
  bool apply_optimistic_stop(const std::string &device_id) override {
    // Restorable: this is the entity's own STOP, which the hub is about to send and which can fail.
    return this->registry_.apply_optimistic_stop(device_id, /*restorable=*/true);
  }

  /// Set an optimistic slat angle ahead of a confirming status poll, and notify.
  /// No-op when the device is unknown, has `optimistic_state == false`, or is not tilt-capable.
  /// See DeviceRegistry::apply_optimistic_tilt() for the full contract and for why a tilt
  /// command cannot rely on its own reply the way a position command can.
  /// Part of HubDevicePort; platform tests drive the entity against a port double instead.
  /// @param device_id    Target device ID.
  /// @param tilt_percent Slat angle in the same percent scale as `IoDevice::tilt` (0-100).
  /// @return true if the optimistic tilt was applied.
  bool apply_optimistic_tilt(const std::string &device_id, float tilt_percent) override {
    return this->registry_.apply_optimistic_tilt(device_id, tilt_percent);
  }

  /// Allow a 1W sender (identified by its node ID) to fire the `esphome.home_io_control_sender_event`
  /// event to Home Assistant. "Sender" is deliberately broader than "remote": the same 1W broadcast
  /// mechanism carries handheld/wall remotes and wind/rain sensors alike (they differ only in the
  /// `originator` byte inside the payload, not in how they address the radio) — see `decode_1w_frame()`.
  /// Overheard 1W traffic is always DEBUG-logged regardless of this list; this only controls which
  /// senders are allowed to reach Home Assistant as an event, independent of whether the sender is
  /// also linked to a device via `add_linked_remote`. Empty by default — a sender must be explicitly
  /// opted in.
  /// @param sender_id Node ID of the 1W sender (remote or sensor).
  void add_exposed_sender(const std::string &sender_id) { this->oneway_receiver_.add_exposed_sender(sender_id); }

  /// Register a configured 1W controller identity (see oneway_controller.h). Called once per
  /// `oneway_controllers:` entry from generated code. Both the source address and the key are
  /// already resolved at schema time — a derived address is computed there so a collision with
  /// the hub's own address or another identity fails the build rather than silently desyncing a
  /// transmitter at runtime.
  /// @param identity Fully-resolved controller identity.
  void add_oneway_controller(const OneWayControllerIdentity &identity) {
    this->oneway_transmitter_.add_identity(identity);
  }

  /// @return The configured 1W controller identities.
  [[nodiscard]] const OneWayControllerRegistry &oneway_controllers() const {
    return this->oneway_transmitter_.identities();
  }

  /// @brief Queue a 1W named command, sent as the given controller identity.
  ///
  /// Goes through the operation queue like every other radio operation (ADR 0013), so a 1W burst
  /// can never interleave with a 2W exchange. Unlike a 2W command this reports nothing back: 1W
  /// has no reply, so a queued command that a device ignores is indistinguishable from one it
  /// obeyed. The "Last 1W Command" diagnostic reports what was *transmitted*, which is the only
  /// half of that the hub can know.
  /// @param controller_id Controller-identity handle from `oneway_controllers:`.
  /// @param cmd Named command (STOP, FAVORITE, VENT); FORCE_OPEN, PARTIAL and PEDESTRIAN have no 1W
  ///        encoding and are not transmitted.
  /// @return The ticket of the queued command, carried by its OneWayCommandReport.
  uint32_t send_oneway_command(const std::string &controller_id, CoverCommand cmd) {
    return this->op_queue_.enqueue_oneway_command(controller_id, cmd);
  }

  /// @brief Queue a 1W numeric position, sent as the given controller identity.
  /// @param controller_id Controller-identity handle from `oneway_controllers:`.
  /// @param position Target position 0–100 (0 = fully open, 100 = fully closed), as the user means it;
  ///        the transmitter mirrors it on the wire for an inverted identity (effective_inverted()).
  /// @return The ticket of the queued position, carried by its OneWayCommandReport.
  uint32_t send_oneway_position(const std::string &controller_id, uint8_t position) override {
    return this->op_queue_.enqueue_oneway_position(controller_id, position);
  }

  /// @brief Queue whichever of position/command a generated button's action resolves to.
  ///
  /// The mapping is applied here, at enqueue time, so the queue only ever holds concrete
  /// operations — OPEN and CLOSE are positions on the wire, not commands, and nothing downstream
  /// should have to know that twice.
  /// @param controller_id Controller-identity handle from `oneway_controllers:`.
  /// @param action Button action to send.
  /// @return The ticket of the queued operation, carried by its OneWayCommandReport.
  uint32_t send_oneway_action(const std::string &controller_id, OneWayButtonAction action) override {
    const OneWayActionEncoding encoding = encode_oneway_action(action);
    if (encoding.is_position)
      return this->send_oneway_position(controller_id, encoding.position);
    return this->send_oneway_command(controller_id, encoding.command);
  }

  /// @brief Queue a 1W enrollment for the given controller identity — the enroll button's press
  /// handler.
  ///
  /// Sends `0x39` (self-directed) then `0x30`, back to back — see
  /// OneWayTransmitter::send_enrollment().
  /// @param controller_id Controller-identity handle from `oneway_controllers:`.
  void send_oneway_enroll(const std::string &controller_id) override {
    this->op_queue_.enqueue_oneway_enroll(controller_id);
  }

  /// @brief Queue a standalone 1W un-enrollment (remove-controller) for the given controller
  /// identity, reached only through the explicitly-named `oneway_remove_controller` native API
  /// action — the same `0x39` send_oneway_enroll() also fires as its own prelude, but here alone.
  ///
  /// @warning **Works only inside the receiver's programming window.** Confirmed on a Somfy Izymo
  /// dimmer only: put the receiver in its programming mode first, then fire this; with no window
  /// open it changes nothing. Other receivers are untested. See ADR 0026 § Consequences.
  /// @param controller_id Controller-identity handle from `oneway_controllers:`.
  void send_oneway_unenroll(const std::string &controller_id) {
    this->op_queue_.enqueue_oneway_unenroll(controller_id);
  }

  /// @brief Subscribe to the report emitted after every 1W command attempt.
  ///
  /// A list rather than a single slot: each identity gets its own "Last 1W Command" sensor, and
  /// each filters the reports down to its own handle.
  /// @param callback Invoked for every attempt, successful or not.
  void add_oneway_command_report_callback(OneWayCommandReportFn callback) override {
    this->oneway_report_callbacks_.push_back(std::move(callback));
  }

  /// @brief Subscribe to the presses of given one-way remotes (HubControlPort).
  /// @param senders Source addresses of the remotes.
  /// @param callback Invoked for each de-duplicated press of one of them.
  void add_oneway_press_callback(std::vector<std::string> senders, OneWayPressFn callback) override {
    this->oneway_press_subscriptions_.push_back({std::move(senders), std::move(callback)});
  }

  /// @brief Whether the identity mirrors open and close on the wire (HubControlPort).
  /// @param controller_id Handle from `oneway_controllers:`.
  [[nodiscard]] bool oneway_identity_inverted(const std::string &controller_id) const override {
    const OneWayControllerIdentity *identity = this->oneway_transmitter_.identities().get(controller_id);
    return identity != nullptr && effective_inverted(*identity);
  }

  /// @return The telemetry recorded for the most recent (or in-progress) pairing attempt.
  [[nodiscard]] const PairingTelemetry &pairing_telemetry() const { return this->pairing_telemetry_; }

  /// @return The most recent pairing attempt as the structured line of PairingTelemetry::result_sensor_string().
  [[nodiscard]] std::string pairing_result_text() const override {
    return this->pairing_telemetry_.result_sensor_string();
  }

  /// Register a callback invoked once, right after every `discover_and_pair_()` attempt
  /// completes — used by the "Last Pairing Result" text sensor to publish a fresh value.
  /// Single-slot: only one platform instance is expected per hub.
  /// @param cb Callable with no arguments.
  void set_pairing_result_callback(std::function<void()> cb) override {
    this->pairing_result_callback_ = std::move(cb);
  }

  /// @return How many device events the DeviceEventLog has recorded since boot.
  [[nodiscard]] uint32_t device_event_count() const { return this->device_event_log_.count(); }

  /// @return The most recent device event rendered as `#<n> t=<uptime s> <SRC> <cmd> <payload hex>`,
  /// or an empty string before the first one. The counter makes a repeated identical report a new
  /// value, which Home Assistant's history needs (it records state changes only).
  [[nodiscard]] const std::string &last_device_event() const override { return this->device_event_log_.last(); }

  /// Record a diagnostic probe's reply on the "Last Device Event" sensor when it is a device event
  /// report (decisions::is_device_event_report()), such as the event a `subscribe_event` probe draws
  /// at once. The reply is only recorded, never applied.
  /// @param reply The probe's reply frame.
  /// @return true when it was recorded.
  bool record_probe_reply_event(const IoFrame &reply);

  /// True while the transfer reader holds a transfer open to @p device_id (TransferReader::transfer_open_to()); the
  /// `read_object` probe refuses then.
  [[nodiscard]] bool transfer_open_to(const std::string &device_id) const {
    return this->transfer_reader_.transfer_open_to(device_id);
  }

  /// Register a callback invoked after every recorded device event, used by the "Last Device Event"
  /// text sensor. Single-slot, mirrors set_pairing_result_callback().
  /// @param cb Callable with no arguments.
  void set_device_event_callback(std::function<void()> cb) override {
    this->device_event_log_.set_callback(std::move(cb));
  }

  /// Note that the radio driver's state changed (RadioStateListener). The driver calls this in the middle of its own
  /// work, so it only sets a flag; loop() acts on it in its next pass, outside any exchange.
  void on_radio_state_changed() override { this->radio_state_dirty_ = true; }
  /// Register a callback that runs in loop() after the radio driver's state changed, and once after setup()
  /// (HubControlPort::add_radio_state_callback()).
  void add_radio_state_callback(std::function<void()> callback) override {
    this->radio_state_callbacks_.push_back(std::move(callback));
  }

  /// @brief Arm or disarm the "Recover System Key" (key extraction) responder.
  ///
  /// Thin forwarder to the KeyExtractionResponder collaborator (key_extraction_responder.h).
  /// Arming picks a fresh throwaway node ID, resets the pairing_responder state machine to
  /// ARMED_IDLE, and schedules a 10-minute auto-off. While armed, the responder's try_handle_frame()
  /// (called from process_received_packet_()) answers pairing frames as an unpaired device would so a user's existing
  /// hub can pair to it and hand over its node_id/system_key (see pairing_responder.h). Disarming — manual, via the HA
  /// switch, on successful extraction, or on auto-off — immediately stops those answers; it never touches the real
  /// device registry or the hub's own node_id_/ system_key_. Part of HubControlPort, through which the hub-level switch
  /// arms it.
  /// @param armed Desired state.
  void set_key_extraction_armed(bool armed) override { this->key_extraction_.set_armed(armed); }

  /// Register a callback invoked whenever the key-extraction armed state changes — manual
  /// toggle, successful extraction, or auto-off timeout — so the switch entity can keep its
  /// displayed state in sync when the hub disarms itself rather than the user. Single-slot,
  /// mirrors set_pairing_result_callback().
  /// @param cb Callable receiving the new armed state.
  void set_key_extraction_armed_callback(std::function<void(bool)> cb) override {
    this->key_extraction_.set_armed_callback(std::move(cb));
  }

  /// Arm or disarm the 1W controller-key adoption listener. Thin forwarder to the OnewayKeyAdoption
  /// collaborator (oneway_key_adoption.h) — while armed, an overheard CMD_ONEWAY_ADD_CONTROLLER
  /// broadcast is decrypted and reported once, after which the listener disarms itself (one
  /// adoption per arm). Receive-only: unlike 2W key extraction this never transmits, it only
  /// listens for a frame a 1W device broadcasts of its own accord. Part of HubControlPort, through
  /// which the hub-level switch arms it.
  /// @param armed Desired state.
  void set_oneway_key_adoption_armed(bool armed) override { this->oneway_key_adoption_.set_armed(armed); }

  /// Register a callback invoked whenever the 1W key-adoption armed state changes — manual
  /// toggle, successful adoption, or auto-off timeout — so the switch entity stays in sync when
  /// the hub disarms itself rather than the user. Single-slot, mirrors
  /// set_key_extraction_armed_callback().
  /// @param cb Callable receiving the new armed state.
  void set_oneway_key_adoption_armed_callback(std::function<void(bool)> cb) override {
    this->oneway_key_adoption_.set_armed_callback(std::move(cb));
  }

  /// Whether the 1W key-adoption listener is currently armed.
  /// @return true while armed.
  [[nodiscard]] bool oneway_key_adoption_armed() const { return this->oneway_key_adoption_.armed(); }

  /// @brief Set whether DiagnosticProbes::probe_device()/probe_sweep() are allowed to run.
  ///
  /// Set once from the `diagnostic_probes:` YAML boolean (`__init__.py`); off by default, so a
  /// build that doesn't opt in never sends an undecoded probe opcode. Not a runtime toggle: there
  /// is no entity and nothing else calls this after setup — the gate is "was this build
  /// configured with `diagnostic_probes: true`", not a state a user flips per session.
  /// @param enabled Desired state.
  void set_diagnostic_probes_enabled(bool enabled) { this->diagnostic_probes_enabled_ = enabled; }

  /// @brief Whether diagnostic probes are enabled for this build.
  [[nodiscard]] bool diagnostic_probes_enabled() const { return this->diagnostic_probes_enabled_; }

  /// @brief Whether radio work is running right now: the one answer to "may another exchange or action start".
  /// @details True while the hub holds its busy state (an exchange, a pairing attempt, a 1W burst, the answer to a
  ///          device's status report) or while a management action's operation runs and is not itself inside the
  ///          hub's exchange path. send_and_receive_() refuses an exchange and ManagementActions::run() refuses an
  ///          action while it is true (ADR 0141): an ESPHome automation can run in the middle of radio work, and what
  ///          it starts there must not open a second exchange inside the first (ADR 0013).
  [[nodiscard]] bool radio_work_running() const;

  // --- Device management (called by platform entities during setup) ---
  /// Add a device to the registry by device ID only (undeclared/legacy path).
  /// Type, subtype and optimistic_state default to UNKNOWN / 0 / true, with no overrides; use the
  /// `DeviceConfig` overload when metadata comes from a YAML declaration.
  /// @param device_id Hexadecimal node ID string.
  void add_device(const std::string &device_id) override;
  /// Add a device to the registry with full metadata from a YAML declaration.
  /// @param device_id Hexadecimal node ID string.
  /// @param cfg Device type/subtype/overrides/optimistic-state metadata.
  void add_device(const std::string &device_id, const DeviceConfig &cfg) override;
  /// Retrieve a device by ID; returns nullptr if not found.
  /// @param device_id Hexadecimal node ID.
  /// @return Pointer to IoDevice, or nullptr.
  IoDevice *get_device(const std::string &device_id) override;
  /// True once loop() has acted on the radio's notification that it latched a failure (a runtime BUSY timeout, for
  /// example). Sticky until a reboot, or until the driver takes its failure back (a bridge whose update made it
  /// usable). Every device's Active Issue sensor reports it.
  [[nodiscard]] bool radio_stopped_responding() const override { return this->radio_failure_reported_; }
  /// Select a device's travel speed at runtime (see IOHomeCoverTravelSpeedSelect and
  /// IOHomeCoverSilentSwitch). Part of HubDevicePort.
  /// @param device_id Hexadecimal node ID string.
  /// @param speed     Speed profile of the device's position moves.
  void set_device_travel_speed(const std::string &device_id, TravelSpeed speed) override;
  /// Register a callback invoked when any device updates.
  /// @param cb Callable with signature void(const std::string&, const IoDevice&).
  void register_device_callback(DeviceUpdateCallback cb) override { this->registry_.subscribe(std::move(cb)); }
  /// @brief The periodic polls, each with its own opt-in schedule (PeriodicPollPolicy).
  ///
  /// STATUS_REFRESH reads nothing of its own and queues an ordinary status request; DEVICE_READING reads one
  /// reading of the reading table (a data object, an event or a limitation: see request_device_reading_()), one
  /// schedule per device and reading; AUTOMATION_LOCK_READ asks a cover whether automations are locked (ADR 0156).
  enum class PeriodicPoll : uint8_t {
    STATUS_REFRESH,  ///< A status read for a device that reported nothing for a whole interval.
    DEVICE_READING,  ///< A scheduled reading (DataObjectSource, EventSource, LimitationSource), keyed by device and
                     ///< reading.
    AUTOMATION_LOCK_READ,  ///< The priority-level read of a cover with `automation_lock: true`: once after boot, then
                           ///< hourly while its Automation Locked sensor is on (ADR 0156).
  };

  /// Configure the optional follow-up polling interval for a registered device.
  /// @param device_id Target device ID.
  /// @param poll_interval_ms Poll interval in milliseconds; zero keeps the legacy one-shot settle poll only.
  void set_device_status_poll_interval(const std::string &device_id, uint32_t poll_interval_ms) override;
  /// Opt a registered device into the status refresh at rest: a status read whenever the device has
  /// not reported its status for a whole interval.
  /// @param device_id Target device ID.
  /// @param interval_ms Refresh interval in milliseconds; zero removes the device from the schedule.
  void set_device_status_refresh_interval(const std::string &device_id, uint32_t interval_ms) override;
  /// Opt a registered device into the scheduled read of one reading. A data-object reading is first read
  /// DEVICE_READING_FIRST_READ_DELAY_MS after the call, then every interval (raised to
  /// DEVICE_READING_MIN_INTERVAL_MS); an event or limitation reading starts at a random delay of
  /// periodic_poll_first_delay_ms() and repeats every interval as given (the YAML validates its floor).
  /// @param device_id Target device ID.
  /// @param reading A reading with a DataObjectSource, EventSource or LimitationSource; any other is ignored, and so
  ///        is a reading whose capability the device lacks.
  /// @param interval_ms Read interval in milliseconds; zero removes the reading from the schedule.
  void set_device_reading_poll_interval(const std::string &device_id, DeviceReading reading,
                                        uint32_t interval_ms) override;

  // --- Heating and hot water: one-line forwarders to HeaterController (ADR 0083) ---
  // The contracts are documented on the HeaterController methods.

  /// @brief Queue a heater write request: the entity's one way to write a register or a water heater's value.
  /// @details The request waits in the operation queue as a control operation (ahead of polls; it replaces the
  ///          device's last waiting request when it writes everything that one writes, otherwise it queues behind) and
  ///          runs from loop() through HeaterController::run_write(); every step and the end are reported to the
  ///          subscribers with the ticket returned here and the request's origin. A request that replaces another
  ///          reports the replaced one as dropped at once.
  /// @see HeaterController::run_write()
  uint32_t queue_heater_write(const HeaterWriteRequest &request) override;
  /// @brief Subscribe to the reports of queued heater writes. @see queue_heater_write()
  void add_heater_write_report_callback(HeaterWriteReportFn callback) override {
    this->heater_write_report_callbacks_.push_back(std::move(callback));
  }
  /// @brief The range a water heater's target is encoded over. @see HeaterController::water_heater_target_range()
  [[nodiscard]] HeatingCardRange water_heater_target_range(const std::string &device_id) const override {
    return this->heater_controller_.water_heater_target_range(device_id);
  }
  /// @brief The step a water heater's target is offered in. @see HeaterController::water_heater_target_step()
  [[nodiscard]] std::optional<float> water_heater_target_step(const std::string &device_id) const override {
    return this->heater_controller_.water_heater_target_step(device_id);
  }
  /// @brief The name a water heater's mode row gives a mode. @see HeaterController::water_heater_mode_name()
  [[nodiscard]] const char *water_heater_mode_name(const std::string &device_id, DhwMode mode) const override {
    return this->heater_controller_.water_heater_mode_name(device_id, mode);
  }
  /// @brief Set the temperature encoding range of a heater (YAML `min_temperature:` / `max_temperature:`).
  /// @see HeaterController::set_device_temperature_range()
  void set_device_temperature_range(const std::string &device_id, float min_c, float max_c) override {
    this->heater_controller_.set_device_temperature_range(device_id, min_c, max_c);
  }
  /// @brief Keep the length the user set for a timed run. @see HeaterController::set_run_length()
  void set_run_length(const std::string &device_id, DeviceReading reading, float minutes) override {
    this->heater_controller_.set_run_length(device_id, reading, minutes);
  }
  /// @brief Have every poll of a heater read the registers of one more reading.
  /// @see HeaterController::enable_device_reading()
  void enable_device_reading(const std::string &device_id, DeviceReading reading) override {
    this->heater_controller_.enable_device_reading(device_id, reading);
  }
  /// @brief Mark a heater as one whose clock the hub keeps in step (YAML `sync_clock: true`).
  /// @see HeaterController::enable_clock_sync()
  void enable_clock_sync(const std::string &device_id) override {
    this->heater_controller_.enable_clock_sync(device_id);
  }
  /// @brief Queue an async position update; returns immediately, executed in loop().
  ///
  /// If a pending SET_TILT operation for the same device is already in the queue, the two are
  /// coalesced into a single SET_POSITION_AND_TILT command to avoid two radio exchanges.
  /// This transparently handles Home Assistant sending cover.set_cover_position and
  /// cover.set_cover_tilt_position as separate rapid calls.
  /// @param device_id Target device ID.
  /// @param position Desired position (0–100).
  void queue_set_device_position(const std::string &device_id, uint8_t position) override;
  /// @brief Queue an async named command (STOP, FAVORITE, VENT, PARTIAL, PEDESTRIAN, FORCE_OPEN);
  /// returns immediately, executed in loop(). PEDESTRIAN is experimental.
  ///
  /// Existing entity/button callers (cover, favorite, vent, partial and pedestrian buttons) intentionally ignore
  /// the return value — they always target a known, already-registered device. It exists so
  /// force_open_device() can report enqueue rejection distinctly from a queued-but-not-yet-run
  /// command.
  /// @param device_id Target device ID.
  /// @param cmd Named command to send.
  /// @return The operation's ticket, carried by its CoverOperationReport (never 0) if the hub is initialized, the
  ///         device is registered, and the command matches its capability class (so the command was enqueued); 0
  ///         otherwise.
  uint32_t queue_device_command(const std::string &device_id, CoverCommand cmd) override;
  /// @brief Queue a position move at automation priority (set_device_position_automatic_()); returns immediately,
  /// executed in loop(). Called by the management action only (through ManagementActionsHub), so it is not part of
  /// HubDevicePort.
  /// @param device_id Target device ID.
  /// @param position Target position, 0–100 (IO scale: 0 = open).
  /// @return The operation's ticket (see queue_device_command()) when queued: the hub is running and the device is a
  ///         declared cover; 0 otherwise.
  uint32_t queue_set_device_position_automatic(const std::string &device_id, uint8_t position);
  /// @brief Queue an async favorite-position write; returns immediately, executed in loop()
  /// through set_favorite_position_().
  /// @param device_id Target device ID.
  /// @param position Position to store, 0-100 on the IO scale (0 = fully open, 100 = fully closed).
  /// @return The operation's ticket (see queue_device_command()) if the hub is initialized, the device is registered
  ///         and it has a favorite position to write, so the write was enqueued; 0 otherwise.
  uint32_t queue_set_favorite_position(const std::string &device_id, uint8_t position);
  /// @brief Queue an async clear of the favorite position; returns immediately, executed in loop() through
  /// clear_favorite_position_().
  /// @param device_id Target device ID.
  /// @return The operation's ticket (see queue_device_command()) if the hub is initialized, the device is registered
  ///         and it has a favorite position to clear, so the write was enqueued; 0 otherwise.
  uint32_t queue_clear_favorite_position(const std::string &device_id);
  /// @brief Queue an async tilt update; returns immediately, executed in loop().
  ///
  /// If a pending SET_POSITION operation for the same device is already in the queue, the two are
  /// coalesced into a single SET_POSITION_AND_TILT command to avoid two radio exchanges.
  /// This transparently handles Home Assistant sending cover.set_cover_position and
  /// cover.set_cover_tilt_position as separate rapid calls.
  /// @param device_id Target device ID.
  /// @param tilt_percent Desired tilt (0–100).
  void queue_set_device_tilt(const std::string &device_id, uint8_t tilt_percent) override;
  /// Queue an async combined position+tilt update; returns immediately, executed in loop().
  /// @param device_id Target device ID.
  /// @param position Desired position (0–100).
  /// @param tilt_percent Desired tilt (0–100).
  void queue_set_device_position_and_tilt(const std::string &device_id, uint8_t position,
                                          uint8_t tilt_percent) override;
  /// Queue an async status request; returns immediately, executed in loop().
  /// @param device_id Target device ID.
  void queue_request_device_status(const std::string &device_id) override;
  /// Queue the scheduled read of one reading; executed in loop() as a background operation (yields to commands and
  /// 1W activity).
  /// @param key Key of the schedule entry (device and reading), as the DEVICE_READING policy holds it.
  void queue_request_device_reading(const std::string &key);
  /// Queue an async device-name request; returns immediately, executed in loop(). Drops the request for a device the
  /// hub does not read the name of after boot (detail::device_reads_name_after_boot()).
  /// @param device_id Target device ID.
  void queue_request_device_name(const std::string &device_id) override;
  /// Queue a pairing operation; executed in loop() when radio idle.
  ///
  /// A press handled within PAIRING_STALE_PRESS_MS of the end of an attempt is dropped with a log
  /// line: pairing blocks loop(), so a press made while it ran is only handled once it ends, when the
  /// device has usually left its pairing mode.
  void queue_discover_and_pair() override;
  /// @brief Entry point for the "Scan Paired Devices" button: run the roll-call and publish its
  /// report to the log and the result event, exactly as the `scan_paired_devices` action does (it starts through
  /// ManagementActions::run()).
  ///
  /// Deliberately not queued through OperationQueue, unlike queue_discover_and_pair(): the
  /// roll-call has no priority, coalescing or dedup semantics to preserve, and it already runs
  /// this way from the native API action. A press is reachable from an ESPHome automation, which can fire
  /// from inside a blocking exchange (an entity callback -> on_value: -> button.press: chain) and would
  /// otherwise re-enter ExchangeEngine mid-exchange; ManagementActions::run() refuses every action while
  /// the hub is in an exchange, so such a press publishes a failed result like every other rejected
  /// management action rather than going silent. See ADR 0013 for why one blocking radio operation at a
  /// time is the whole concurrency model.
  ///
  /// Blocks the ESPHome loop for up to roughly 6 × `pairing_discovery_wait_ms` (both power-class
  /// passes, three channels each; fewer if `scan_power_classes` narrows the sweep) and will log the
  /// "operation took a long time" warning, same as the action — see docs/pairing.md.
  void trigger_scan_paired_devices() override;
  /// Start a management action by name (HubControlPort): ManagementActions::run().
  void run_management_action(const std::string &name, const std::vector<std::string> &args) override;
  /// Attach a listener to the hub's event exit (HubControlPort).
  void add_event_listener(HubEventListener &listener) override { this->hub_events_.add_listener(listener); }
  /// Queue a light position; the loop sends it through the direct set_light_position_(), so radio work stays
  /// serialized on the main loop. queue_set_light_state() is a thin binary-position wrapper around this.
  /// @param device_id Target device ID.
  /// @param position Desired IO position (0-100).
  void queue_set_light_position(const std::string &device_id, uint8_t position) override;
  /// Queue a heat level for an exterior heater (set_fan_position_() runs it from the loop).
  /// @param device_id Target device ID.
  /// @param position Desired IO position (0-100).
  void queue_set_fan_position(const std::string &device_id, uint8_t position) override;
  /// Queue a binary on/off light command; the loop sends it as one of the two extreme positions.
  /// @param device_id Target device ID.
  /// @param on Desired on/off state.
  void queue_set_light_state(const std::string &device_id, bool on) override;
  /// Queue a switch state (set_switch_state_() runs it from the loop).
  /// @param device_id Target device ID.
  /// @param on Desired on/off state.
  void queue_set_switch_state(const std::string &device_id, bool on) override;
  /// Queue a lock state (set_lock_state_() runs it from the loop).
  /// @param device_id Target device ID.
  /// @param locked Desired locked/unlocked state.
  void queue_set_lock_state(const std::string &device_id, bool locked) override;

#ifdef IOHOME_BRIDGE_FIRMWARE_UPDATE
  /// The bridge update button: forwards to the BridgeFirmwareUpdateController, after the radio-work check (ADR 0141).
  void trigger_bridge_firmware_update() override;
  [[nodiscard]] std::string bridge_firmware_status() const override {
    return this->bridge_firmware_update_.status_text();
  }
#endif

#ifdef IOHOME_LR1121_FIRMWARE_UPDATE
  /// @brief Entry point for the "Flash LR1121 Radio Firmware" button. Forwards to the
  /// Lr1121FirmwareUpdateController collaborator (lr1121_firmware_update_controller.h).
  ///
  /// Only exists when a `lr1121_firmware_update:` block is configured. See
  /// lr1121_firmware_update_controller.cpp for the full contract, including the safety invariant
  /// that every bootloader excursion this triggers must end in either radio_->init() or
  /// App.safe_reboot() — there is no third option.
  ///
  /// A press while radio work runs is ignored here, before the collaborator sees it (ADR 0141). The
  /// collaborator's own guard knows only `busy_`; radio_work_running() also holds while a hub action
  /// talks to the radio itself, and an automation fired from inside that work can press the button.
  void trigger_lr1121_firmware_update() override;

#ifdef IOHOME_LR1121_BOOTLOADER_UPDATE
  /// @brief Set by the "Allow LR1121 Bootloader Rewrite (Irreversible)" switch's write_state().
  /// Thin forwarder to the Lr1121FirmwareUpdateController collaborator.
  ///
  /// A permission, not an override: this can only convert a cached
  /// BootloaderUpgradePath::AVAILABLE verdict into "run the three-stage sequence" (bootloader
  /// ADR 0021) -- it never affects REJECT_WRONG_CHIP, the post-entry sanity
  /// check, the busy_ guard, or any other verdict. Read once, at button-press time
  /// (trigger_lr1121_firmware_update()); the ESPHome loop is blocked for the whole three-stage
  /// sequence once it starts, so the switch cannot change mid-flash. Deliberately not named
  /// anything with "armed" -- lr1121_flash_confirmation_armed_ already means the two-press window
  /// this switch *replaces* for its own path, and a reader must never have to guess which is meant.
  void set_bootloader_rewrite_allowed(bool allowed) override {
    this->lr1121_firmware_update_.set_bootloader_rewrite_allowed(allowed);
  }
#endif
#endif

 protected:
  // === Direct operations: not public ===
  // Each of these runs its exchange at once. Nothing outside the hub starts one: the queue's dispatcher calls them
  // from loop(), and the calls the hub builds for its collaborators (make_management_actions_hub_(), the heater
  // controller's, the transfer reader's) reach the ones an action or a reader needs the result of. A caller that
  // only wants a command sent uses the queue_* form, which is public. tests/hub/hub_public_surface_test.cpp holds
  // this list. Access control keeps them out of the public part.
  /// Send a position command to a device.
  /// @param device_id Target device ID.
  /// @param position Desired position, 0–100 (open→closed). Named commands (STOP, FAVORITE,
  ///        VENT) go through execute_device_command_()/create_execute_command() instead.
  /// @return true if device acknowledged; false on timeout or radio error, or when the device's
  ///         features do not accept the value (an intermediate position on a device without
  ///         device_feature::LEVELS): nothing is sent and the optimistic target is withdrawn.
  bool set_device_position_(const std::string &device_id, uint8_t position);
  /// Send a position move at automation priority (AUTOMATIC_EXECUTE_ACEI) and record the motor's answer in
  /// IoDevice::automation_lock (decisions::automation_lock_after()). A refusal withdraws nothing on the device and
  /// shows on the Active Issue sensor, like any refused command.
  /// @param device_id Target device ID.
  /// @param position Desired position, 0–100 (IO scale: 0 = open).
  /// @return How the command ended: accepted() when it counts as delivered; NOT_STARTED for an unknown device and for
  ///         a position the device's features do not accept (nothing is sent, as in set_device_position_()).
  CommandAnswer set_device_position_automatic_(const std::string &device_id, uint8_t position);
  /// Store a position as the device's favorite ("My") position, with CMD_SET_STORED_POSITION.
  /// @param device_id Target device ID.
  /// @param position Position to store, 0-100 on the IO scale (0 = fully open, 100 = fully closed).
  /// @return How the write ended: accepted() when the device acknowledged it. NOT_STARTED when it is not a cover with
  ///         a favorite position or the frame could not be built; the other kinds when the exchange failed. The
  ///         position the device acknowledged is logged (INFO; WARN with the result code's name when the code is not
  ///         0); that log does not change the answer.
  CommandAnswer set_favorite_position_(const std::string &device_id, uint8_t position);
  /// Clear the device's favorite ("My") position, with the CMD_SET_STORED_POSITION write of
  /// create_clear_stored_position().
  /// @param device_id Target device ID.
  /// @return How the write ended, as set_favorite_position_(). The acknowledgement is logged as
  /// set_favorite_position_()
  ///         logs its own.
  CommandAnswer clear_favorite_position_(const std::string &device_id);
  /// The one exchange of set_favorite_position_() and clear_favorite_position_(): a stored-position write to a cover
  /// that has a favorite position, with the acknowledgement logged.
  /// @param device_id Target device ID.
  /// @param action Phrase for the logs, e.g. "clear favorite position".
  /// @param build_write Fills the write frame from the resolved device; returns false when it cannot be built.
  /// @return How the write ended (CommandAnswer).
  CommandAnswer write_favorite_position_(
      const std::string &device_id, const char *action,
      const std::function<bool(IoFrame &request, const IoDevice &device)> &build_write);
  /// The queue-time check of queue_set_favorite_position() and queue_clear_favorite_position(): the hub is running and
  /// the device is a registered cover with a favorite position. A device that cannot take it is logged as rejected.
  /// @param device_id Target device ID.
  /// @param action Phrase for the rejection log, e.g. "clear favorite position".
  /// @return true when the write may be queued.
  bool queue_favorite_write_accepted_(const std::string &device_id, const char *action);
  /// Send a tilt command to a tilt‑capable cover.
  /// @param device_id Target device ID.
  /// @param tilt_percent Desired tilt (0–100).
  /// @return true if device acknowledged; false otherwise.
  bool set_device_tilt_(const std::string &device_id, uint8_t tilt_percent);
  /// Set both position and tilt of a tilt-capable cover in one atomic command.
  /// @param device_id Target device ID.
  /// @param position Desired position (0–100, open→closed).
  /// @param tilt_percent Desired tilt (0–100).
  /// @return true if device acknowledged; false otherwise.
  bool set_device_position_and_tilt_(const std::string &device_id, uint8_t position, uint8_t tilt_percent);
  /// Request current status from a device.
  /// @param device_id Target device ID.
  /// @return true if status frame was received and processed.
  bool request_device_status_(const std::string &device_id);
  /// Read one reading that is a scheduled read: defer while the device moves, then ask for it by its source.
  ///
  /// A data-object reading queues a transfer read of its recipe; the answer arrives later, from the loop, and is
  /// folded in by apply_device_reading_answer_(). An event or limitation reading is one exchange (the event
  /// subscription, the limitation read) whose answer is the reading, accepted only inside it (ADR 0022, ADR 0064), so
  /// it never reaches the position decode and cannot move a device's position or target; a moving device is not
  /// asked and the poll is deferred instead.
  /// @param device_id Target device ID.
  /// @param reading A reading with a DataObjectSource, EventSource or LimitationSource.
  /// A data-object reading whose last read is still queued or running is not queued again (ADR 0108).
  /// @return true if a data-object read was queued or an answer of the captured shape arrived and was applied.
  bool request_device_reading_(const std::string &device_id, DeviceReading reading);
  /// Request the stored device name from a device.
  /// @param device_id Target device ID.
  /// @return true if a name response frame was received and processed.
  bool request_device_name_(const std::string &device_id);
  /// Discover and pair a device that is in pairing mode.
  /// @return true if pairing completed successfully; false otherwise.
  bool discover_and_pair_();
  /// Pair a device the YAML declares, by address, with no discovery. See
  /// PairingEngine::pair_declared_device().
  /// @param device_id Target device ID.
  /// @return The refusal before anything was sent, or whether the device confirmed the key.
  DeclaredPairingResult pair_declared_device_(const std::string &device_id);
  /// Pull the key from the controller with the given node ID, with no discovery. See PairingEngine::pull_key_from().
  /// Holds the busy flag, stamps the pairing end and fires the pairing-result callback, as discover_and_pair_() does.
  /// @param controller Node ID of the controller (NODE_ID_SIZE bytes).
  /// @return The refusal before anything was sent, or how the pull ended.
  PullKeyResult pull_key_from_(const uint8_t controller[NODE_ID_SIZE]);
  /// Send an arbitrary IO position (0-100) to a light entity. Internally mapped to the shared
  /// execute path; a binary light sends the two extremes through queue_set_light_state(), a dimmable
  /// one anything in between through queue_set_light_position().
  /// @param device_id Target device ID.
  /// @param position Desired IO position (0-100); this device family's convention maps 0 to full
  ///        brightness and 100 to off, the same 0-100 scale platform_cover.cpp uses.
  /// @return true if device acknowledged.
  bool set_light_position_(const std::string &device_id, uint8_t position);
  /// Send a heat level to an exterior heater (a fan entity) as an IO position. Mapped to the shared
  /// execute path, like set_light_position_().
  /// @param device_id Target device ID.
  /// @param position Desired IO position (0-100): 0 = full heat, 100 = off (the KLF 200 exterior
  ///        heating mapping, MP = position x 0x200).
  /// @return true if device acknowledged.
  bool set_fan_position_(const std::string &device_id, uint8_t position);
  /// Semantic binary helper for switch entities. Internally mapped to the shared execute path.
  /// @param device_id Target device ID.
  /// @param on Desired on/off state.
  /// @return true if device acknowledged.
  bool set_switch_state_(const std::string &device_id, bool on);
  /// Semantic lock helper for lock entities. Internally mapped to the shared execute path.
  /// @param device_id Target device ID.
  /// @param locked Desired locked/unlocked state.
  /// @return true if device acknowledged.
  bool set_lock_state_(const std::string &device_id, bool locked);

  /// Run one authenticated request/answer exchange on the command channel with the shared exchange bookkeeping
  /// (exchange counters, link health of every ending, result code of an error reply, device event reports) and
  /// no poll backoff. The path of the `read_object` probe and of the transfer reader.
  /// @param device_id Target device ID.
  /// @param request Request frame to send.
  /// @param[out] response The device's reply.
  /// @return REPLY when a reply frame, an error reply included, is in @p response; otherwise whether the device at
  ///         least accepted the request (ACCEPTED_NO_REPLY) or stayed silent (SILENT).
  RecordedAnswer exchange_recorded_(const std::string &device_id, const IoFrame &request, IoFrame &response);

  // --- Protocol-level operations ---
  /// Transmit a raw IoFrame on the current frequency with given preamble length.
  /// @param frame IoFrame to transmit.
  /// @param freq RF frequency in Hz.
  /// @param preamble Preamble length in bytes (e.g. `SHORT_PREAMBLE`, or a
  ///        tuning-configured duration such as `start_preamble_ms`, converted to bytes).
  bool transmit_frame_(const IoFrame &frame, uint32_t freq, uint16_t preamble);
  /// @brief Run @p work with busy_ held, then restore busy_ to what it was.
  /// @details For radio work that runs outside send_and_receive_() and the pairing wrappers: the answer to a
  ///          device's status report (its challenge wait and acknowledgements) and the key-extraction responder's
  ///          sends and listen slices. radio_work_running() holds while busy_ is set, so an automation fired from
  ///          inside that work (by a log line it writes) can start neither an action nor an exchange inside it.
  ///          Restores rather than clears, so a caller that already holds busy_ (a 1W burst) keeps it.
  /// @param work Callable that does the radio work; its result is returned.
  template<typename F> auto with_busy_(F &&work) {
    const bool was_busy = this->busy_;
    this->busy_ = true;
    if constexpr (std::is_void_v<decltype(work())>) {
      work();
      this->busy_ = was_busy;
    } else {
      auto result = work();
      this->busy_ = was_busy;
      return result;
    }
  }
  /// Main request/response exchange with retry and automatic authentication. Every exchange ends
  /// with StatusPollPolicy::on_exchange_ended(), so it moves an open catch-up burst's read out
  /// (ADR 0080).
  /// @param request Outbound request IoFrame.
  /// @param response Output: received response IoFrame.
  /// @param freq RF frequency in Hz.
  /// @param attempts A transmit-attempt cap (forwarded to ExchangeEngine::send_and_receive()), or a
  ///        read kind whose plan the engine builds for @p request (the engine builds the plan itself, once).
  /// @return The outcome. ExchangeOutcome::REFUSED, with one error line naming the device and nothing sent, while
  ///         radio_work_running() holds (ADR 0141): a fault of the hub, since nothing reaches it in normal operation.
  ///         exchange_and_record_() ends it as an exchange that got no reply. The busy state found is restored at the
  ///         end, never cleared.
  ExchangeOutcome send_and_receive_(const IoFrame &request, IoFrame &response, uint32_t freq,
                                    const decisions::AttemptRequest &attempts = EXCHANGE_RETRY_COUNT);

  /// Handle an inbound authenticated command from a device (status updates, etc.).
  /// @param request Inbound authenticated request (e.g., CMD_STATUS_UPDATE).
  /// @param freq RF frequency the packet arrived on.
  /// @return true if authentication succeeded; false otherwise.
  bool authenticate_request_(const IoFrame &request, uint32_t freq);
  /// Parse a received frame, merge supported device state or metadata, and notify callbacks.
  /// @param packet Raw radio packet containing a parsed IoFrame.
  void process_received_packet_(const RadioRxPacket &packet);

  /// The 1W branch of process_received_packet_(): note the frame in the OneWayReceiver, decode it, let key
  /// adoption observe it, drop a repeat of the previous press, then log it, fire the sender event and
  /// follow a linked remote's press. That order is load-bearing: activity and pairing gestures count
  /// repeats, and key adoption sees every frame before the duplicate filter.
  /// @param frame Parsed frame with the CTRL0 1W bit set.
  /// @param now millis() when the frame was heard: now for an idle frame, the wait's time for one an
  ///        exchange kept, so the duplicate filter and burst window see the real arrival.
  /// @param rssi_dbm RSSI of the capture, in dBm.
  void handle_oneway_frame_(const IoFrame &frame, uint32_t now, int16_t rssi_dbm);

  /// Run the 1W frames heard inside an exchange through handle_oneway_frame_(), oldest first, at
  /// their arrival times. Called at the top of loop(), so it precedes the idle receive, the
  /// burst-window check and the next queued operation.
  void drain_overheard_oneway_frames_();

  /// Handle an authenticated CMD_STATUS_UPDATE from a registered device: a device event report
  /// (decisions::is_device_event_report()) is recorded, any other 0x71 is applied as a position update.
  /// @param id The device's node ID string.
  /// @param dev The device record.
  /// @param frame The status update.
  void apply_status_update_(const std::string &id, IoDevice &dev, const IoFrame &frame);

  /// Record @p frame as a device event when decisions::should_record_device_event() says it
  /// qualifies. The receive path's single decision point; the exchange paths record a device event
  /// report they took off the air through record_device_event_() directly.
  /// @param frame The received frame.
  /// @param reached_unhandled_fallback True from the fallback after every other handler declined.
  /// @return true when the frame was recorded.
  bool record_if_device_event_(const IoFrame &frame, bool reached_unhandled_fallback);

  /// Record a device event report, or a frame from a registered device that nothing else here
  /// handles, in the DeviceEventLog; INFO with `diagnostic_probes: true`, DEBUG otherwise. The
  /// recording never answers the frame and never applies it to the device record, whatever it claims
  /// to carry (ADR 0022, ADR 0060). The one acknowledgement is the ordinary one: a CMD_STATUS_UPDATE
  /// addressed to this hub is authenticated and acknowledged with CMD_STATUS_UPDATE_RESP before it
  /// gets here, whatever event it carries.
  /// @param frame The received frame; its source is a registered device.
  void record_device_event_(const IoFrame &frame) {
    this->device_event_log_.record(frame, this->diagnostic_probes_enabled_);
  }

  /// True while the key-extraction responder is mid-attempt and still within its bounded listen
  /// window. Thin forwarder to KeyExtractionResponder::awaiting_reply() (key_extraction_responder.h)
  /// — kept on the hub because defer_background_poll_() and tests/hub/hub_core_test.cpp reach it here,
  /// mirroring the two set_key_extraction_armed* bindings.
  [[nodiscard]] bool key_extraction_awaiting_reply_() const { return this->key_extraction_.awaiting_reply(); }

  /// One idle pass of listening for the key-extraction responder's peer, in place of the generic idle
  /// hop while key_extraction_awaiting_reply_(). Inside the session window
  /// (KeyExtractionResponder::in_session_hold()) it keeps the radio on the session's channel, where
  /// the peer's in-session frame comes; after it, a rotating listen over all three channels for one
  /// KEY_EXTRACTION_SCAN_SLICE_MS slice, handing a received frame to process_received_packet_().
  /// While a discovery answer waits for its slot, the slice ends at that slot (and is skipped once
  /// it has come), so the scheduler sends the answer on time.
  void listen_for_key_extraction_peer_();

  /// Extract supported position or metadata info from a response frame and merge it into the device record.
  /// @param frame IoFrame containing a supported inbound command such as CMD_PRIVATE_RESP,
  /// CMD_STATUS_UPDATE, CMD_GET_NAME_RESP, or CMD_GET_INFO2_RESP.
  /// @param trust_position False to apply `is_stopped` but skip target/position decode for a
  /// CMD_PRIVATE_RESP — the immediate reply to our own just-sent CMD_EXECUTE echoes stale
  /// pre-command target/current values on at least some devices (see
  /// tests/corpus/captures/exchange/somfy_awning_exchange_ack_reports_stale_target_*.yaml), so
  /// execute_request_and_update_() passes false there; every other caller trusts as before.
  void update_device_status_(const IoFrame &frame, bool trust_position = true);
  /// The device just reported its status: move its status refresh (if it has one) a whole interval out.
  /// @param device_id Device that reported.
  void note_status_reported_(const std::string &device_id);
  /// Schedule a delayed status poll for a registered device using the Component timeout API.
  /// @param device_id ID of the device to poll.
  /// @param delay_ms Delay in milliseconds before polling.
  /// @note Uses ESPHome's set_timeout() mechanism; the callback executes in loop().
  ///       A zero delay schedules immediately on the next loop iteration.
  void schedule_status_poll_(const std::string &device_id, uint32_t delay_ms);
  /// Begin bounded follow-up polling for a device after a command or overheard remote activity.
  /// @param device_id ID of the device to poll.
  /// @param initial_delay_ms Delay before the first follow-up poll.
  void begin_status_poll_tracking_(const std::string &device_id, uint32_t initial_delay_ms);
  /// Settle every device whose polling window ran out (StatusPollPolicy::pop_ended_device()).
  /// A device still settling — its last report said "stopped" off its target and the confirming
  /// poll never came back — is taken as at rest there: with no poll left, the device's own flag
  /// stands. Any other device is left as it is.
  void settle_ended_status_tracking_();

  /// Say once, when the driver's failed state changes: an error line, ESPHome's warning status and every device's
  /// Active Issue sensor; and say when it ends (a bridge that was updated).
  void report_radio_failure_change_();
  /// Hold ESPHome's continuous-loop request while the radio is set up and has not failed, release it
  /// otherwise (decisions::wants_continuous_loop()). Idempotent; called from loop() after the radio's state changed
  /// and once after setup, the one place the request is decided.
  void update_idle_loop_request_();
  /// Arm the confirming poll that follows a command, because a CMD_EXECUTE reply is never trusted
  /// for position (see update_device_status_()'s trust_position parameter) and therefore leaves the
  /// hub with no idea where the device actually is. Re-arms the bounded tracking window rather than
  /// only setting a due time: the same untrusted reply clears that window whenever it claims the
  /// device is stopped, and pop_due_device() discards a due poll that has no active window. An
  /// already-scheduled earlier poll wins.
  /// @param device_id Device the command was sent to.
  /// @param for_stop True for STOP (and position POS_STOP), which settles under
  ///        STOP_SETTLE_POLL_CAP_MS instead of the normal settle cadence.
  void arm_execute_confirmation_poll_(const std::string &device_id, bool for_stop);
  /// The one rule for a STOP that reaches a device, whoever sent it (this hub's accepted STOP, another
  /// two-way controller's, a linked one-way remote's; ADR 0145): the device's remaining-time hold
  /// ends (end_moving_until(); its moving evidence stays) and the next status poll is the post-STOP
  /// settle read. Opens a tracking window only when none is active, so a running poll ladder is not
  /// reset; the settle mark is set after that, because begin_tracking() drops it. Call after the
  /// polls the same frame arms. A device whose status is not read is left alone.
  /// \todo Not yet confirmed on hardware: a remote STOP on a low-power VELUX blind with this change.
  /// @param device_id Device the STOP reached.
  void note_stop_reached_(const std::string &device_id);
  /// Schedule status polls for a fixed list of devices (shared by the id-linked and
  /// class-linked 1W paths).
  /// @param device_ids Devices to poll.
  /// @param delay_ms Poll delay in milliseconds.
  void schedule_device_polls_(const std::vector<std::string> &device_ids, uint32_t delay_ms);
  /// Whether background radio work (a queued status poll or other background operation, a queued transfer read)
  /// may run now: the radio is not in an exchange, the hub is not in radio test mode, no key-extraction attempt
  /// is waiting for its peer's next frame and no linked 1W remote is transmitting. A background exchange is
  /// blocking and owns the radio for 1-3 s; dispatched while a remote is still transmitting it would blind the
  /// hub to the rest of the press, and while the key-extraction responder is listening for its peer's next frame
  /// (an expected CMD_KEY_TRANSFER (0x32), say) it would swallow it — see listen_for_key_extraction_peer_() for
  /// the other half of that listen. The one list of these conditions: loop() gates the operation queue on it
  /// (defer_background_poll_()) and the transfer reader's steps wait on it.
  [[nodiscard]] bool background_radio_allowed_() const {
    return !this->busy_ && !this->radio_test_mode_ && !this->key_extraction_awaiting_reply_() &&
           !this->oneway_receiver_.defers_background_poll(true, millis());
  }
  /// Whether loop() should skip dispatching the queue this iteration: the pending work is a background
  /// operation and background_radio_allowed_() says no. Only background operations yield, a user command must
  /// never wait on any kind of background activity.
  [[nodiscard]] bool defer_background_poll_() const {
    const bool next_op_is_background =
        !this->op_queue_.empty() && OperationQueue::is_background_op(this->op_queue_.front().type);
    return next_op_is_background && !this->background_radio_allowed_();
  }
  /// Decide, and act on, what a frame of another controller means for one registered device: a
  /// heard write, or a device challenge that follows no heard read, arms a tracked poll; any other
  /// frame arms one only if the device was not read recently (StatusPollPolicy::on_foreign_frame());
  /// while such a poll is pending the frame only pushes its timer out. A frame that arms nothing
  /// changes neither the tracking window nor the failure streaks.
  /// @param device_id Registered device the frame concerns.
  /// @param kind Request to the device, or the device's challenge to another controller.
  /// @param controller The other controller's node ID (request source, or challenge destination).
  /// @param cmd Command of the heard frame.
  void act_on_foreign_frame_(const std::string &device_id, ForeignFrameKind kind, const std::string &controller,
                             uint8_t cmd);
  /// Record that a pairing attempt ran (discover_and_pair_(), pair_declared_device_(), pull_key_from_()): stamp
  /// `last_pairing_end_ms_` (never 0) and fire the pairing-result callback, so "Last Pairing Result" republishes.
  /// Not called for a request refused before anything was sent.
  void note_pairing_attempt_ended_();
  /// Log the node ID of the sender of an overheard request (not one of ours, not our own): how a user
  /// reads a controller's ID for the `pull_key` action. Each source at most once per
  /// decisions::HeardSourceLog::INTERVAL_MS, so a neighbour's controller polling its devices does not fill the log.
  /// @param frame The parsed frame.
  void log_heard_controller_(const IoFrame &frame);
  /// Handle a status frame (CMD_PRIVATE_RESP, or a CMD_STATUS_UPDATE not addressed to us) that one of our devices
  /// sent to another controller, or a CMD_PRIVATE_RESP to us outside an exchange (ADR 0131). Its content is never
  /// applied (ADR 0022), but the frame is real evidence the device is on air, so it stamps link health (last contact,
  /// signal strength) and nothing else. Logged at INFO once per device per decisions::HeardSourceLog::INTERVAL_MS,
  /// otherwise at DEBUG: where a second two-way controller shares a device this happens on every poll, so it is
  /// normal traffic rather than a fault. A reply to us is logged at DEBUG only. A frame from a node that is not
  /// registered is a frame issue (detail::log_frame_issue(): DEBUG, a warning only when it is addressed to this hub or
  /// to a registered device).
  /// @param frame The parsed frame.
  /// @param len Serialized length, for the DEBUG line.
  void handle_overheard_status_(const IoFrame &frame, uint8_t len);
  /// Hand a registered device's challenge (0x3C) to another controller to act_on_foreign_frame_().
  /// A challenge addressed to this hub, from an unregistered node, or a 0x3D is left alone.
  /// @param frame An exchange-internal frame (is_exchange_internal_command()).
  void note_foreign_challenge_(const IoFrame &frame);
  /// A device telling the hub's own node id that a register changed (ADR 0151): queue one status read of the device
  /// the frame comes from (or from the node one address below it), transmit nothing and apply nothing of the frame.
  /// A registered device that is sent no status read (device_reads_status()) is passed over.
  /// @param frame A parsed 2W frame.
  /// @return true when it was such a write from a registered device with a status read, and its read is queued.
  bool read_after_pushed_register_write_(const IoFrame &frame);
  /// Hand another controller's frame to act_on_foreign_frame_(): per the registered device it is
  /// addressed to, or per device linked to its source when that is a linked 2W controller.
  /// @param frame A parsed 2W frame that is not a status reply.
  /// @return true when the frame was another controller's request and has been handled.
  bool act_on_overheard_request_(const IoFrame &frame);
  /// Resolve the set of devices a 1W frame should affect: devices linked to the sending remote
  /// by node ID, plus — when the frame targets a typed broadcast (e.g. "all awnings") — devices
  /// linked to that device class, deduplicated so a device linked both ways is touched once.
  /// @param info Already-decoded 1W frame info (see decode_1w_frame()).
  /// @param src_id Sender's node ID as a string (already computed by the caller).
  /// @return Deduplicated device IDs (may be empty).
  [[nodiscard]] std::vector<std::string> resolve_1w_target_devices_(const OneWayFrameInfo &info,
                                                                    const std::string &src_id) const;
  /// Apply optimistic target state to every device in @p device_ids, when the decoded frame
  /// carries a resolvable intent. Skips devices whose known type doesn't match the frame's
  /// typed-broadcast target (an "all awnings" press must not optimistically move a linked
  /// shutter — it is still polled by schedule_device_polls_()). No-op per device when that
  /// device has `optimistic_state == false` (see DeviceRegistry::apply_optimistic_target()).
  /// @param info Already-decoded 1W frame info (see decode_1w_frame()).
  /// @param device_ids Devices to apply optimistic state to (see resolve_1w_target_devices_()).
  /// @return true if the intent resolved to a STOP (caller should poll immediately).
  bool apply_optimistic_linked_state_(const OneWayFrameInfo &info, const std::vector<std::string> &device_ids);
  /// React to a deduplicated 1W press from a remote: apply the optimistic state to the devices it
  /// controls (resolve_1w_target_devices_()), schedule their status polls (at once after a STOP,
  /// otherwise after `remote_activity_poll_delay_ms`) and, when switched on, open the catch-up burst
  /// (StatusPollPolicy::on_linked_remote_activity(), ADR 0080). No-op for a remote that controls none, and for a
  /// frame that is a known report (decisions::follow_for_linked_remote_frame()): nothing of this runs after it.
  /// @param info Already-decoded 1W frame info (see decode_1w_frame()).
  /// @param src_id Sender's node ID as a string (already computed by the caller).
  void follow_linked_remote_press_(const OneWayFrameInfo &info, const std::string &src_id);
  /// The follow-up both a linked remote's press and the hub's own one-way command share: the optimistic state
  /// of @p target_devices, their status polls (at once after a STOP, otherwise after
  /// `remote_activity_poll_delay_ms`) and, when switched on, the catch-up burst (ADR 0080).
  /// @param info Wire values of the frame (see decode_1w_frame()).
  /// @param target_devices Devices to follow it; none makes this a no-op.
  void follow_press_on_devices_(const OneWayFrameInfo &info, const std::vector<std::string> &target_devices);
  /// Follow the hub's own one-way command on the devices its identity drives (`drives:`, ADR 0116): the same
  /// follow-up as for a linked remote's press, from the wire values of the frame that went out. Does
  /// nothing for a burst that did not reach the radio or a frame without a command (decisions::
  /// follows_own_oneway_command()). Fires no sender event: that event reports other controllers.
  /// @param report What the transmitter did, from its report callback.
  void follow_own_oneway_command_(const OneWayCommandReport &report);
  /// Deliver a de-duplicated press to the subscribers of its sender (add_oneway_press_callback()). Nothing is
  /// transmitted. A frame without a command is not a press a subscriber can use and is not delivered.
  /// @param info Already-decoded 1W frame info (see decode_1w_frame()).
  /// @param src_id Source node ID of the frame as a hexadecimal string.
  void notify_oneway_press_subscribers_(const OneWayFrameInfo &info, const std::string &src_id);
  /// Emit the sender event (HubEvents) for a decoded 1W frame, if a listener wants it and the sender is exposed.
  /// DEBUG-logs the reason when it does not fire (no client connected / sender not exposed) so a
  /// live log capture can distinguish "never reached this check" from "reached it and skipped".
  /// @param info Already-decoded 1W frame info (see decode_1w_frame()).
  /// @param linked True if the sender is linked to at least one registered device.
  /// @param src_id Sender's node ID as a string (already computed by the caller).
  void maybe_fire_sender_event_(const OneWayFrameInfo &info, bool linked, const std::string &src_id);
  /// Handle an explicit CMD_ERROR_RESP refusal from the device: record the result code, stamp link
  /// health, and schedule the poll backoff. Kept apart from exchange_and_record_() so that
  /// function's outcome dispatch stays readable — a refusal is a distinct concern from "what did the
  /// exchange achieve".
  /// @param device_id Target device ID.
  /// @param request Outbound request frame that drew the refusal.
  /// @param response The CMD_ERROR_RESP frame.
  /// @param retry_after_fail_ms If non-zero, schedules next status poll after this delay.
  /// @param caller_reads_reply True when the caller takes the error reply as its answer (RequestOptions::
  ///        error_reply_is_answer): nothing is recorded, stamped or scheduled here.
  /// @return Always false; a refusal is never a success.
  bool handle_error_response_(const std::string &device_id, const IoFrame &request, const IoFrame &response,
                              uint32_t retry_after_fail_ms, bool caller_reads_reply = false);

  /// The schedule of one periodic poll.
  /// @param poll Which poll.
  /// @return The PeriodicPollPolicy instance that schedules it.
  PeriodicPollPolicy &periodic_poll_policy_(PeriodicPoll poll);

  /// Opt a registered device into one periodic poll; the public set_device_*_interval() setters
  /// forward here. Does nothing for an unknown device.
  /// @param poll Which poll.
  /// @param device_id Target device ID.
  /// @param interval_ms Poll interval in milliseconds; zero removes the device from the schedule.
  void set_periodic_poll_interval_(PeriodicPoll poll, const std::string &device_id, uint32_t interval_ms);

  /// The exchange of an event or limitation reading: send the source kind's request, decode the answer, fold the
  /// result into the device record. The device is registered, stopped and has the reading.
  /// @param device_id Target device ID.
  /// @param row The reading's row, whose source is an EventSource or a LimitationSource.
  /// @return true if an answer of the captured shape arrived and was applied.
  bool request_frame_reading_(const std::string &device_id, const DeviceReadingRow &row);

  /// A scheduled event or limitation reading the device refused with "command unknown" (ADR 0146): warn once, mark
  /// the reading absent (which drops the stored value), take it off the schedule until the next boot and tell
  /// subscribers, the way a data object the device does not have ends its poll. Counts no miss.
  /// @param device_id Target device ID.
  /// @param row The refused reading's row.
  /// @param yaml_key The YAML key that declares the reading's poll, named in the warning.
  void stop_refused_reading_(const std::string &device_id, const DeviceReadingRow &row, const std::string &yaml_key);

  /// Fold one scheduled read's outcome into the device record: a value replaces the stored one and clears the miss
  /// count; a miss keeps the last value until PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN, after which a reading with
  /// ReadingStale::DROP loses it. Logs a change at INFO and tells subscribers in every case.
  /// @param device_id Target device ID.
  /// @param reading Which reading.
  /// @param value The decoded value of an answered read, empty for a miss.
  /// @param detail_text Extra text for the state-change log line, empty for a miss.
  /// @param unanswered True when the device sent nothing back at all, so the miss is retried once
  ///        after PERIODIC_POLL_MISS_RETRY_MS before it counts.
  void apply_periodic_reading_(const std::string &device_id, DeviceReading reading, const std::optional<float> &value,
                               const std::string &detail_text, bool unanswered);

  /// Fold the end of a data-object read into the device record: a value is stored through
  /// apply_periodic_reading_(); a failed read, an empty open or an open the device declines with a status other than
  /// "no such object" (busy, another transfer open) counts as a miss and keeps the last value; an error reply to the
  /// open, the status "no such object" (3) or a read the hub itself refuses marks the reading absent until the next
  /// boot (one warning); a read another controller cut off is asked again soon without
  /// counting (ADR 0102).
  /// @param device_id Target device ID.
  /// @param reading The reading that was read.
  /// @param outcome How the transfer read ended.
  /// @param data The bytes the read returned.
  void apply_device_reading_answer_(const std::string &device_id, DeviceReading reading, TransferOutcome outcome,
                                    const std::vector<uint8_t> &data);

  /// The key under which the DEVICE_READING schedule holds a device's reading.
  [[nodiscard]] static std::string device_reading_key(const std::string &device_id, DeviceReading reading);

  /// Queue the priority-level read of a cover that comes due on the AUTOMATION_LOCK_READ schedule; executed in loop()
  /// as a background operation. Does nothing for a device the hub no longer knows.
  /// @param device_id Cover whose lock is read.
  void queue_automation_lock_read_(const std::string &device_id);

  /// The priority-level read (REQUEST_PRIORITY_LOCK): ask the cover for a lock at the level automatic moves use and
  /// set the Automation Locked sensor from the answer (decisions::priority_lock_answer(), ADR 0156). A cover that is
  /// not opted in, whose reads have ended or that is moving is not asked (a moving one is asked again soon, not
  /// counted). An error answer to the request is no fault: it never reaches the device's last result.
  /// @param device_id Cover whose lock is read.
  void read_priority_lock_(const std::string &device_id);

  /// Fold the end of a priority-level read into the sensor and the schedule: LOCKED and FREE set the lock (FREE also
  /// takes the cover off the hourly schedule), UNSUPPORTED ends the reads with one warning, OTHER keeps the lock and
  /// the hourly read of a locked cover and takes any other cover off the schedule until its lock turns on,
  /// NONE asks once more after PERIODIC_POLL_MISS_RETRY_MS and ends the reads after
  /// PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN unanswered reads when no answer ever came in this boot.
  /// @param device_id Cover that was asked.
  /// @param answer What the answer said.
  void apply_priority_lock_answer_(const std::string &device_id, decisions::PriorityLockAnswer answer);

  /// Put a cover's lock reads on the schedule for boot: the first one at the polls' random first delay.
  /// @param device_id Cover that declares `automation_lock: true`.
  void begin_automation_lock_reads_(const std::string &device_id);

  /// Keep the hourly schedule of a cover's lock reads in step with its Automation Locked sensor: a lock that turns on
  /// starts the hourly read (one jittered hour from now), a lock that turns off removes it. Nothing happens for a cover
  /// that is not opted in or whose reads have ended.
  /// @param device_id Cover whose lock changed.
  /// @param lock The new lock.
  void follow_automation_lock_schedule_(const std::string &device_id, AutomationLock lock);

  /// End a cover's lock reads until the next boot: off the schedule, and nothing puts them back.
  /// @param device_id Cover whose reads end.
  void end_automation_lock_reads_(const std::string &device_id);

  /// Log that @p device_id reported nothing for a refresh interval and queue its status read.
  void queue_status_refresh_(const std::string &device_id);

  /// Queue every periodic poll that is due: walks one list of PeriodicPoll rows, each with what to
  /// queue for its due device or reading.
  void queue_due_periodic_polls_();
  /// Read every device with `linked_remotes` once, when a burst of linked-remote activity has been
  /// followed by `remote_activity_catchup_poll_ms` without an exchange (ADR 0080). Each read is a
  /// one-off status read marked state-unknown (StatusPollPolicy::start_catchup_read()); it opens no
  /// follow-up window of its own, an answer that says moving does. A read that gets no answer is read
  /// once more one catch-up delay later (StatusPollPolicy::take_due_catchup_retries(), ADR 0095); a
  /// second silence ends it.
  void queue_due_catchup_reads_();

  /// @brief What exchange_and_record_() found.
  enum class RequestResult : uint8_t {
    FAILED,               ///< No usable reply: silence.
    ACCEPTED_NO_PAYLOAD,  ///< The device accepted a request that needs a payload (not a CMD_EXECUTE) but sent none;
                          ///< bookkept as a failure exactly like FAILED, kept apart only so a caller can say so.
    UNCONFIRMED,          ///< A CMD_EXECUTE the device accepted but never closed; counted as success, no reply frame.
    ERROR_REPLY,          ///< The device refused with CMD_ERROR_RESP; handle_error_response_() has recorded it.
    REPLY,                ///< The device answered; the caller interprets the reply frame.
  };

  /// @brief Per-request knobs of exchange_and_record_().
  struct RequestOptions {
    bool warn_on_no_response;            ///< Log a warning when no response arrives.
    uint32_t retry_after_fail_ms;        ///< If non-zero, drives the status-poll backoff and failure streaks.
    decisions::AttemptRequest attempts;  ///< Attempt cap or read kind forwarded to send_and_receive_().
    /// An error reply to this request is an answer of its own, not a fault: it is not recorded as the device's last
    /// result and not warned. The caller reads it and stamps link health itself (the priority-level read).
    bool error_reply_is_answer{false};
  };

  /// send_and_receive_() on the command channel, except that a device event report
  /// (decisions::is_device_event_report()) taken as the reply is recorded (record_device_event_())
  /// and the request asked once more; a second report in a row, or one answering an EXECUTE that is
  /// not safe to repeat, ends it as FAILED.
  /// @param request Outbound request frame.
  /// @param response Filled with the reply on SUCCESS_WITH_RESPONSE; never a device event report then.
  /// @param attempts Attempt budget per send, as for send_and_receive_().
  /// @return The exchange outcome.
  ExchangeOutcome exchange_past_device_event_(const IoFrame &request, IoFrame &response,
                                              const decisions::AttemptRequest &attempts);

  /// Run one authenticated request/response exchange on the standard command channel and record
  /// its outcome: exchange-outcome and timeout counters, link health, challenge-seen handling,
  /// CMD_ERROR_RESP handling, debug logs and (when requested) the status-poll backoff. It does not
  /// interpret a reply — callers decide what a REPLY means.
  /// @param device_id Target device ID.
  /// @param request Outbound request frame.
  /// @param[out] response The device's reply, valid for RequestResult::REPLY and ERROR_REPLY.
  /// @param options See RequestOptions.
  /// @return What happened, see RequestResult. An exchange refused by send_and_receive_() ends as FAILED, before any
  ///         bookkeeping.
  RequestResult exchange_and_record_(const std::string &device_id, const IoFrame &request, IoFrame &response,
                                     const RequestOptions &options);

  /// Shared request/response helper for high-level operations: exchange_and_record_() plus
  /// update_device_status_() on a reply.
  /// @param device_id Target device ID.
  /// @param request Outbound request frame.
  /// @param warn_on_no_response If true, logs a warning when no response is received.
  /// @param retry_after_fail_ms If non-zero, schedules next status poll after this delay on failure.
  /// @param attempts Attempt cap or read kind, forwarded to send_and_receive_().
  /// @param reply_out If not null, receives the device's reply when it closed the exchange with one
  ///        (CommandAnswer::replied()); left alone for every other end.
  /// @return How the request ended, see CommandAnswer. A reply to a CMD_EXECUTE that says the device kept to a limit
  ///         of its own (decisions::execute_reply_limit_result()) ends as CommandAnswer::Kind::LIMITED; the device's
  ///         state is updated from it like from any reply.
  CommandAnswer exchange_and_update_(const std::string &device_id, const IoFrame &request, bool warn_on_no_response,
                                     uint32_t retry_after_fail_ms, const decisions::AttemptRequest &attempts,
                                     IoFrame *reply_out = nullptr);

  /// exchange_and_update_() for callers that only ask whether the request was answered.
  /// @param device_id Target device ID.
  /// @param request Outbound request frame.
  /// @param warn_on_no_response If true, logs a warning when no response is received.
  /// @param retry_after_fail_ms If non-zero, schedules next status poll after this delay on failure.
  /// @param attempts Attempt cap or read kind, forwarded to send_and_receive_(). Defaults to the full
  ///        EXCHANGE_RETRY_COUNT; a cover's status poll passes its read kind
  ///        (decisions::scheduled_poll_read_kind()).
  /// @return true when the device replied, or when a CMD_EXECUTE was accepted without a reply —
  ///         every other command's unconfirmed acceptance is still a failure here (see
  ///         @ref ExchangeOutcome and decisions::retry_after_unconfirmed_accept_is_safe()). false also when the
  ///         exchange did not start (CommandAnswer::Kind::NOT_STARTED); a caller that must tell that apart asks
  ///         exchange_and_update_().
  bool execute_request_and_update_(const std::string &device_id, const IoFrame &request, bool warn_on_no_response,
                                   uint32_t retry_after_fail_ms = 0,
                                   const decisions::AttemptRequest &attempts = EXCHANGE_RETRY_COUNT);

  /// @brief Everything one execute-family operation needs beyond its own guard and frame builder.
  struct ExecuteRequestSpec {
    const char *action;   ///< Verb/phrase for the "Sending ..." and rejection logs.
    bool settle_as_stop;  ///< Passed through to arm_execute_confirmation_poll_().
  };
  /// Funnel for the four execute-family operations: runs try_execute_operation_() and, on any
  /// answer that is not accepted() (the command will not reach the device), withdraws the optimistic prediction the
  /// entity applied at control() time via DeviceRegistry::rollback_optimistic(). Wrapping rather
  /// than inlining the rollback keeps every current and future failure exit covered by one call.
  /// @param device_id Target device ID.
  /// @param spec Pre-formatted action phrase and the settle-as-stop flag.
  /// @param accepts Capability guard; returns false to reject the operation for this device.
  /// @param rejection_profile Expected-profile label for the rejection log.
  /// @param build Fills the request frame from the resolved device; returns false on failure.
  /// @return How the command ended, as try_execute_operation_() answers it.
  CommandAnswer run_execute_operation_(const std::string &device_id, const ExecuteRequestSpec &spec,
                                       const std::function<bool(const IoDevice &)> &accepts,
                                       const char *rejection_profile,
                                       const std::function<bool(IoFrame &, const IoDevice &)> &build);

  /// Shared skeleton for the four execute-family operations (position, named command, tilt,
  /// position+tilt): device lookup + initialized guard, capability guard, poll-tracking start,
  /// "Sending ..." log, frame build, exchange, failure backoff, and the settle poll. The four
  /// public methods supply only their guard predicate, rejection profile label, and frame
  /// builder. A movement goes through run_execute_operation_(), which owns the failure rollback; a command
  /// with nothing to roll back (a stored favourite, a water heater's command) calls this directly.
  /// @param device_id Target device ID.
  /// @param spec Pre-formatted action phrase and the settle-as-stop flag.
  /// @param accepts Capability guard; returns false to reject the operation for this device.
  /// @param rejection_profile Expected-profile label for the rejection log.
  /// @param build Fills the request frame from the resolved device; returns false on failure.
  /// @param reply_out If not null, receives the device's reply when the command was taken (see exchange_and_update_()).
  /// @return How the command ended: accepted() when the exchange succeeded and the settle poll was armed;
  ///         CommandAnswer::Kind::NOT_STARTED when nothing went out (unknown device or hub not set up, a guard
  ///         rejection or a frame that could not be built, each logged here except the first); otherwise the
  ///         device's answer.
  CommandAnswer try_execute_operation_(const std::string &device_id, const ExecuteRequestSpec &spec,
                                       const std::function<bool(const IoDevice &)> &accepts,
                                       const char *rejection_profile,
                                       const std::function<bool(IoFrame &, const IoDevice &)> &build,
                                       IoFrame *reply_out = nullptr);

  /// Attempts for a cover's status read: its read kind (a settling read or a look at a busy device,
  /// decisions::scheduled_poll_read_kind()), consuming the poll's STOP and confirming-read marks.
  /// @param device_id Device being polled.
  /// @param scheduler_managed True when StatusPollPolicy is tracking the device (a ladder stands behind the poll).
  /// @param state_unknown True for a catch-up read (StatusPollPolicy::take_state_unknown()).
  [[nodiscard]] decisions::AttemptRequest cover_poll_attempts_(const std::string &device_id, bool scheduler_managed,
                                                               bool state_unknown = false);

  /// Execute a named device command (STOP, FAVORITE, VENT, PARTIAL, PEDESTRIAN, FORCE_OPEN) via the
  /// authenticated exchange.
  /// A named position (NAMED_POSITIONS) goes out only to a device whose features include its bit.
  /// @param device_id Target device ID.
  /// @param cmd Named command to execute.
  /// @return How the command ended: accepted() when the device acknowledged it; NOT_STARTED when nothing went out,
  ///         including a named position the device's features lack.
  CommandAnswer execute_device_command_(const std::string &device_id, CoverCommand cmd);
  /// Open a window in rain the way its remote does (CoverCommand::RAIN_OVERRIDE_OPEN, ADR 0154): the rain-override
  /// EXECUTE (create_execute_rain_override()), then, only when the window closed that exchange with a reply, the move
  /// to RAIN_OVERRIDE_OPEN_POSITION_PERCENT. A refusal, no answer or a challenge it never closed ends the command with
  /// the second frame unsent. Both go through the normal authenticated exchange, one after the other, in the radio work
  /// of the command that called this.
  /// @param device_id Target device ID.
  /// @return How the command ended: the move's answer when the window took the override; NOT_STARTED if the device
  ///         lacks device_feature::RAIN_OVERRIDE (nothing is sent); the override's own answer when the window refused
  ///         it or did not answer, with a challenge it never closed counted as no answer (no move follows it).
  CommandAnswer open_in_rain_(const std::string &device_id);
  /// Set IoDevice::automation_lock and notify subscribers; nothing happens when it already has that value. A change
  /// also forgets a priority-level read that said free and moves the cover's hourly read
  /// (follow_automation_lock_schedule_()).
  /// @param device_id Target device ID.
  /// @param lock The new value.
  void set_automation_lock_(const std::string &device_id, AutomationLock lock);
  /// Let the automation lock of the covers a heard A/M switch reaches (its `linked_remotes` covers) follow its flip
  /// (decisions::automation_lock_after()).
  /// @param info The decoded 1W frame.
  /// @param devices The devices the sender is linked to.
  void apply_mode_switch_(const OneWayFrameInfo &info, const std::vector<std::string> &devices);
  /// Shared bookkeeping for every 1W transmit: mark the radio busy for the duration of `send`,
  /// then record it as 1W activity so background polls back off for it exactly as they do for a
  /// remote's burst — the radio is equally busy either way. Every 1W execute must go through this;
  /// a future one that skips it would compile, pass, and silently break poll-deferral.
  /// @param send Callable that performs the actual transmit; takes no arguments.
  template<typename F> void execute_oneway_(F &&send) {
    this->busy_ = true;
    send();
    this->busy_ = false;
    this->oneway_receiver_.note_activity(millis());
  }
  /// Send a queued 1W named command. Unlike its 2W sibling this returns nothing: there is no
  /// acknowledgement to report, and success here would only mean "bytes left the radio".
  /// @param controller_id Controller-identity handle.
  /// @param cmd Named command to send.
  /// @param ticket The operation's ticket, carried by the report.
  void execute_oneway_command_(const std::string &controller_id, CoverCommand cmd, uint32_t ticket);
  /// Send a queued 1W numeric position. See execute_oneway_command_().
  /// @param controller_id Controller-identity handle.
  /// @param position Target position 0–100.
  /// @param ticket The operation's ticket, carried by the report.
  void execute_oneway_position_(const std::string &controller_id, uint8_t position, uint32_t ticket);
  /// Send a queued 1W enrollment (add-controller). See execute_oneway_command_().
  /// @param controller_id Controller-identity handle.
  void execute_oneway_enroll_(const std::string &controller_id);
  /// Send a queued 1W un-enrollment (remove-controller). See execute_oneway_command_().
  /// @param controller_id Controller-identity handle.
  void execute_oneway_unenroll_(const std::string &controller_id);
  /// Fire all registered device update callbacks for the given device ID.
  /// @param id Device ID that updated.
  void notify_device_update_(const std::string &id);
  /// @brief Build the calls the heater controller reaches the hub through (ADR 0083).
  ///
  /// Lives on the hub because the calls need protected access (`set_timeout()`) and the hub's private
  /// exchange and execute helpers; called from the initializer list, so every lambda only captures `this`.
  /// @return The injected calls.
  HeaterControllerHub make_heater_controller_hub_();
  /// @brief Build the calls the management actions reach the hub through (ADR 0143).
  ///
  /// Lives on the hub for the same reasons as make_heater_controller_hub_(): the calls need the direct operations
  /// above, the heater controller and the one-way transmitter, which are not public. Called from the initializer
  /// list, so every lambda only captures `this`.
  /// @return The injected calls.
  ManagementActionsHub make_management_actions_hub_();
  /// @brief Build the calls the transfer reader reaches the hub through (ADR 0099).
  ///
  /// Lives on the hub for the same reasons as make_heater_controller_hub_(): the calls need protected access
  /// (`set_timeout()`) and the hub's private predicate and exchange helpers.
  /// @return The injected calls.
  TransferReaderHub make_transfer_reader_hub_();
  /// Apply backoff after a failed background status poll and log the result.
  /// @param device_id Target device ID.
  /// @param auth_like True when the failed exchange saw a 0x3C challenge.
  /// @param device_moving True when the failed request was a single-try status poll of a device
  ///        the hub believes is travelling; its first misses keep the normal cadence
  ///        (StatusPollPolicy::on_exchange_failed()).
  void schedule_background_poll_backoff_(const std::string &device_id, bool auth_like, bool device_moving = false);
  /// Pop next pending operation from the queue and execute it (set position, request status, discover).
  void process_pending_operation_();
  /// Report how a queued cover operation ended (ADR 0155): builds its CoverOperationReport from @p answer and
  /// delivers it to every subscriber (ManagementActionsHub::add_cover_operation_report_callback).
  /// @param ticket The ticket the queue returned for the operation.
  /// @param answer How its command ended.
  void report_cover_operation_(uint32_t ticket, const CommandAnswer &answer);
  /// Run a queued HEATER_WRITE through HeaterController::run_write() and deliver its reports, with the operation's
  /// ticket and origin, to the subscribers of add_heater_write_report_callback().
  /// @param operation The HEATER_WRITE: device, steps and ticket.
  void run_heater_write_(const PendingOperation &operation);
  /// Deliver one heater write report to every subscriber.
  /// @param report The report; its ticket and origin are set.
  void report_heater_write_(const HeaterWriteReport &report);

  // --- Exchange helpers (thin wrappers delegating to ExchangeEngine) ---

  /// Log the last exchange debug snapshot (delegates to exchange_engine_).
  void log_exchange_debug_(const char *device_id) const { this->exchange_engine_.log_debug(device_id); }

  /// Log the last exchange debug snapshot for an accepted-but-unconfirmed exchange, at INFO.
  void log_exchange_unconfirmed_debug_(const char *device_id) const {
    this->exchange_engine_.log_debug_unconfirmed(device_id);
  }

  // --- Tuning ---
  /// Apply the current tuning configuration to the active radio driver.
  void apply_tuning_to_radio_();
  /// @brief Warn once when `low_power_wake_ms` is longer than a one-way receiver was seen to obey.
  ///
  /// Names the setting, its value and the first affected identity (decisions::wake_up_too_long_for()). Advice only:
  /// nothing is rejected or shortened. Called from dump_config() and after a run-time change of the setting.
  void warn_if_wake_too_long_for_oneway_() const;
  /// @brief Convert the deprecated byte-denominated preamble keys to durations on this radio (ADR 0097).
  void convert_legacy_preamble_bytes_();
  /// @brief The part of setup() that follows a successful radio init(): convert the legacy preamble keys, ask the
  /// radio whether it can carry the tuning (RadioDriver::accepts_tuning()), and only then mark the hub initialized,
  /// register the actions and apply the tuning. A refused tuning fails setup and leaves the hub uninitialized, so no
  /// entity or action reaches a radio that would send a wake-up other than the one configured.
  /// @param chip_name The chip's name for the start-up log line.
  void start_initialized_radio_(const char *chip_name);

  // --- Management actions (offered to users by the link, started through ManagementActions::run()) ---
  /// Offer the management actions to Home Assistant, or log once that they are not available; called from setup().
  void register_management_actions_() { this->native_api_link_.register_actions(); }

  // --- Frequency hopping ---
  void hop_frequency_();

  // --- Radio driver selection (called once from setup()) ---
  /// Select and construct the radio driver named by the required `radio_type` config field.
  ///
  /// Kept as its own method rather than inlined into setup(): the three-way chip branch
  /// (SX1276/SX1262/LR1121) is enough logic on its own that folding it into setup() pushes
  /// that function's cognitive complexity past clang-tidy's threshold.
  /// Validates the pins each driver needs and logs a clear error (without calling
  /// mark_failed() itself — the caller decides how to react) when a required pin is
  /// missing. On success, `*chip_name_out` is set to a static string naming the selected
  /// chip (used for logging), and the returned pointer is the heap-allocated (not yet
  /// initialized) driver instance.
  /// @param chip_name_out Output: human-readable chip name for logging (always set,
  ///                      even on failure, to the best-known name for error messages).
  /// @return Newly allocated RadioDriver, or nullptr if pin validation or allocation failed.
  RadioDriver *select_and_construct_radio_(const char **chip_name_out);

  /// @brief Emit the 1W controller identities to the config dump — node, class, and the resolved
  /// ACEI / broadcast (ADR 0031). Factored out of dump_config() to keep its cognitive complexity
  /// under the clang-tidy threshold.
  void dump_oneway_controllers_config_() const;
  /// @brief Emit the devices one identity drives (`drives:`, ADR 0116) under its 1W Controllers entry.
  /// @param identity The identity whose address keys its `drives:` links in the registry.
  void dump_oneway_driven_devices_(const OneWayControllerIdentity &identity) const;
  /// @brief Emit, for each device the YAML declares, whether it counts as low-power and where that value comes
  /// from (its own `low_power:` or the radio's band default).
  void dump_device_power_class_config_();
  /// @brief Emit the Linked Remotes section of the config dump: the real remotes from
  /// `linked_remotes:` and the devices each one is linked to. `drives:` links share the registry's
  /// remote map but are left out here; dump_oneway_driven_devices_() lists them.
  void dump_linked_remotes_config_() const;
  /// @brief Whether @p node_id is the address of a configured one-way identity.
  ///
  /// The registry stores a `drives:` link under the identity's address, next to the real remote
  /// links (ADR 0116); the config dump uses this to list each kind in its own section. An identity's
  /// address can never also be a linked remote: the YAML validation rejects that collision.
  /// @param node_id A 6-hex-character node ID, as the registry keys it.
  /// @return true when a `oneway_controllers:` entry has that address.
  [[nodiscard]] bool is_oneway_identity_address_(const std::string &node_id) const;

#ifdef IOHOME_LR1121_FIRMWARE_UPDATE
  // --- LR1121 firmware update: thin forwarders to the Lr1121FirmwareUpdateController collaborator
  //     (lr1121_firmware_update_controller.h). setup()/dump_config() keep calling these names; the
  //     orchestration and every safety invariant live in the collaborator's .cpp. ---
  /// Boot-time bootloader-version excursion — forwards. Called from setup() after
  /// select_and_construct_radio_() and before radio_->init().
  void run_lr1121_boot_time_bootloader_read_() { this->lr1121_firmware_update_.run_boot_time_bootloader_read(); }
  /// Compute and cache the flash verdict once radio_->init() has produced (or failed to produce)
  /// an installed-firmware-version read — forwards. Called from setup() regardless of whether
  /// init() succeeded.
  void cache_lr1121_flash_verdict_() { this->lr1121_firmware_update_.cache_flash_verdict(); }
  /// Emit the bootloader version and cached flash verdict to the config dump — forwards. Called
  /// from dump_config(), next to the existing radio_->dump_debug() call.
  void dump_lr1121_firmware_update_debug_() const { this->lr1121_firmware_update_.dump_debug(); }
#endif

  // --- Radio driver ---
  RadioDriver *radio_{nullptr};

  // --- Hardware pins (set by YAML codegen, passed to radio driver in setup) ---
  InternalGPIOPin *rst_pin_{nullptr};
  InternalGPIOPin *dio0_pin_{nullptr};        ///< SX1276 DIO0 interrupt
  InternalGPIOPin *dio4_pin_{nullptr};        ///< SX1276 DIO4 preamble detect (optional)
  InternalGPIOPin *dio1_pin_{nullptr};        ///< SX1262 DIO1 interrupt; also carries the LR1121's DIO9 IRQ line
  InternalGPIOPin *busy_pin_{nullptr};        ///< SX1262/LR1121 BUSY pin
  InternalGPIOPin *fem_en_pin_{nullptr};      ///< Front-end module enable
  InternalGPIOPin *vfem_pin_{nullptr};        ///< Front-end module power
  InternalGPIOPin *fem_pa_pin_{nullptr};      ///< Front-end module PA switch
  FemProfile fem_profile_{FemProfile::NONE};  ///< Which FEM part fem_pa_pin_ belongs to, if any.

  // --- Configuration (from YAML) ---
  std::string node_id_str_;
  std::string system_key_str_;
  std::string radio_type_;  ///< "sx1276", "sx1262", "lr1121" or "bridle"; required by the YAML schema.
#ifdef IOHOME_BRIDLE
  /// dump_config() lines of a Bridle bridge: its UART, band, trace switch and requested TX power.
  void dump_bridle_config_();
  UartByteStream uart_stream_;                 ///< The byte stream to a Bridle co-processor.
  std::optional<int8_t> bridle_tx_power_dbm_;  ///< Requested TX power; unset = the radio's maximum.
  bool bridle_trace_{false};                   ///< `bridle_trace:` -- log every Bridle message.
  std::string bridle_band_{"io_2g4"};          ///< `bridle_band:` -- "io_2g4" or "io_868"; picks the PHY profile.
#endif
  /// Why setup() gave up on the radio, or empty. Printed by dump_config so log clients that connect
  /// after boot see the cause, not only ESPHome's generic "marked FAILED" line.
  std::string radio_failure_reason_;
  /// Set once loop() has reported a radio that latched a failure, so the report (an error line, ESPHome's warning
  /// status and a republish of every device) is made once per change, however many notifications arrive.
  bool radio_failure_reported_{false};
  /// Set by on_radio_state_changed() and once at the end of setup(); loop() clears it and handles the change
  /// (report_radio_failure_change_(), update_idle_loop_request_(), radio_state_callbacks_).
  bool radio_state_dirty_{false};
  std::vector<std::function<void()>> radio_state_callbacks_;  ///< Subscribers to add_radio_state_callback().
  /// ESPHome's request for a loop that runs without waiting for its interval, held while the radio is
  /// idle-listening so the idle channel hop runs on its own timer (ADR 0086). Decided by
  /// update_idle_loop_request_().
  HighFrequencyLoopRequester idle_loop_;
  uint8_t node_id_[NODE_ID_SIZE]{};
  uint8_t system_key_[AES_KEY_SIZE]{};
  uint8_t tx_power_{DEFAULT_TX_POWER_DBM};
  uint8_t pa_pin_{DEFAULT_PA_PIN_PA_BOOST};
  uint8_t tcxo_voltage_{DEFAULT_TCXO_VOLTAGE_SETTING_1P8V};  ///< SX1262/LR1121 TCXO voltage setting (default 1.8 V)

  // --- Runtime state ---
  /// Primary channel of the Wi-Fi the hub is connected to, 0 when there is none (Wi-Fi not built in, not connected).
  [[nodiscard]] static int32_t wifi_channel();

  /// Centre frequency in Hz of the Wi-Fi channel the hub is connected on, 0 when there is no Wi-Fi (not built in, not
  /// connected, channel unknown). The engine keeps the channels of a request away from it (ADR 0132).
  [[nodiscard]] static uint32_t wifi_centre_hz();

  /// Logs the Wi-Fi coexistence hint at most once, after Wi-Fi has connected: when the hub's Wi-Fi channel
  /// takes channels of the radio's band out of the requests (decisions::wifi_coexistence()), one INFO line names
  /// the io channels given up and the Wi-Fi channels that would keep them. The ESP sees only its primary 20 MHz
  /// channel; an access point on 40 MHz is wider than the guard. A band the Wi-Fi is far from, 868 MHz included,
  /// never produces the line.
  /// @return true when the line was logged on this call.
  bool log_wifi_coexistence_hint_();

  bool wifi_hint_done_{false};  ///< The hint is evaluated until Wi-Fi has a channel, then never again.

  bool initialized_{false};
  bool busy_{false};
  /// millis() when the last pairing attempt ended; 0 before the first one (see queue_discover_and_pair()).
  uint32_t last_pairing_end_ms_{0};
  bool radio_test_mode_{false};  ///< When true, loop() is suspended for loopback testing.
  TuningConfig tuning_{};        ///< Runtime tuning overrides.
  DeviceRegistry registry_;
  /// Invoked once after every pairing attempt completes; see set_pairing_result_callback().
  std::function<void()> pairing_result_callback_;
  /// Device events recorded since boot, the last one's text and its subscriber.
  DeviceEventLog device_event_log_;
  /// Whether diagnostic probes (DiagnosticProbes::probe_device()/probe_sweep()) are enabled.
  /// False by default so a build that didn't opt in via `diagnostic_probes: true` never sends an
  /// undecoded probe opcode. See set_diagnostic_probes_enabled().
  bool diagnostic_probes_enabled_{false};
  decisions::HeardSourceLog heard_sources_;  ///< Which overheard request sources log_heard_controller_() names.
  StatusPollPolicy poll_policy_;
  PeriodicPollPolicy status_refresh_policy_;        ///< Schedule of the opt-in status refresh at rest.
  PeriodicPollPolicy device_reading_poll_policy_;   ///< Schedule of the scheduled readings, by device_reading_key().
  PeriodicPollPolicy automation_lock_read_policy_;  ///< Schedule of the priority-level reads, by device id.
  /// Covers whose lock reads ended in this boot (not supported, silent, or contradicted by a refused move).
  std::set<std::string> automation_lock_reads_ended_;
  /// Covers that answered a lock read in this boot, with any frame: a cover that did is no silent one.
  std::set<std::string> automation_lock_read_answered_;
  /// Covers whose latest observation of the lock is a read that said free, until the next automatic move or a change
  /// of the lock: a refusal for priority right after it contradicts the read.
  std::set<std::string> automation_lock_read_said_free_;
  /// One scheduled reading: the key it has in device_reading_poll_policy_ and what it names.
  struct DeviceReadingPoll {
    std::string key;
    std::string device_id;
    DeviceReading reading;
    bool in_flight{false};  ///< A data-object read of it is queued or running in the transfer reader (ADR 0108).
  };
  std::vector<DeviceReadingPoll> device_reading_polls_;  ///< Every reading with a schedule entry.
  /// Keys of the entries written with TransferWriteEntry::read_back_twice that no read has reached since.
  std::set<std::string> read_back_twice_keys_;
  OperationQueue op_queue_;
  /// Per-attempt pairing telemetry. PairingEngine records into it and, during an attempt, attaches it
  /// to ExchangeEngine as its TransmitObserver.
  PairingTelemetry pairing_telemetry_;
  /// Receive-side state of overheard 1W frames: burst window, duplicate filter, pairing-gesture sighting
  /// and sender allowlist. Declared before pairing_engine_, which holds a reference to its sighting, so
  /// member-init order matches the initializer list.
  OneWayReceiver oneway_receiver_;
  ExchangeEngine exchange_engine_;  ///< Owns all authenticated exchange and LBT/hop logic.
  PairingEngine pairing_engine_;    ///< Owns the three-phase device pairing flow.
  /// The exit for an action result and a remote press (ADR 0137). Declared before the collaborators that emit through
  /// it and the link that listens, so member-init order matches the initializer list.
  HubEvents hub_events_;
  /// Subscribers to the reports of queued cover operations. Declared before management_actions_, which subscribes in
  /// its constructor.
  std::vector<CoverOperationReportFn> cover_operation_report_callbacks_;
  ManagementActions management_actions_;  ///< Owns rename, identify, force-open, scan_paired_devices, and other
                                          ///< hub-level actions, and the one function that starts them.
  /// The only code that names the native API: offers management_actions_ to Home Assistant and sends hub_events_ to
  /// it. Empty in a build without `api:`.
  NativeApiLink native_api_link_;
  /// Owns the heater and water heater writes and register reads (ADR 0083). Declared after registry_, radio_,
  /// initialized_, node_id_ and exchange_engine_, which it references, so member-init order matches the
  /// initializer list.
  HeaterController heater_controller_;
  /// The local time of the `time:` entry `time_id:` names; empty without one (set_time_source()). Read through
  /// HeaterControllerHub::wall_clock, only for a heater that asked for its clock.
  std::function<std::optional<HeaterClock>()> time_source_;
  /// Owns the queued, non-blocking reads of device data objects (ADR 0099). Declared after node_id_ and
  /// heater_controller_ so member-init order matches the initializer list.
  TransferReader transfer_reader_;
  /// Owns the 1W controller identities, their rolling-sequence counters and the transmit burst.
  /// The third collaborator that drives the radio (ADR 0004), and the only one that awaits
  /// nothing — 1W has no reply to wait for.
  /// Its send methods transmit with no queue and without asking whether radio work runs, so the hub hands it out
  /// to nothing: a test subclass exposes the member.
  OneWayTransmitter oneway_transmitter_;
  /// Opt-in, receive-only 1W controller-key adoption listener (oneway_key_adoption.cpp). Armed via
  /// the "Recover 1W Controller Key" switch; observes an overheard CMD_ONEWAY_ADD_CONTROLLER and
  /// reports the key once, then disarms. Declared after oneway_transmitter_ so member-init order
  /// matches the initializer list.
  OnewayKeyAdoption oneway_key_adoption_;
  /// Device-role responder for the "Recover System Key" feature (key_extraction_responder.cpp).
  /// Owns the pairing_responder::ResponderContext, the throwaway-ID/auto-off/grace-window
  /// machinery, and the device-role reply TX. Declared after registry_/radio_/tuning_/node_id_
  /// (which it references) and after oneway_key_adoption_ so member-init order matches the
  /// initializer list.
  KeyExtractionResponder key_extraction_;
#if defined(IOHOME_BRIDGE_FIRMWARE_UPDATE) || defined(IOHOME_LR1121_FIRMWARE_UPDATE)
  /// Action names of the firmware-update results, as `on_action_result` and the native API event carry them.
  static constexpr const char *ACTION_UPDATE_BRIDGE_FIRMWARE = "update_bridge_firmware";
  static constexpr const char *ACTION_UPDATE_LR1121_FIRMWARE = "update_lr1121_firmware";
  /// Say that a firmware update finished: the log line, and the ACTION_RESULT event through HubEvents. The one path for
  /// both the bridge update and the LR1121 update.
  /// @param action Name of the result (`update_bridge_firmware`, `update_lr1121_firmware`).
  void publish_firmware_update_result_(const char *action, bool success, const std::string &message);
#endif
#ifdef IOHOME_BRIDGE_FIRMWARE_UPDATE
  /// The update of the Bridle bridge's firmware (bridge_firmware_update_controller.h): the carried image, the
  /// two-press confirmation and the update run. Guarded member and guarded initializer.
  BridgeFirmwareUpdateController bridge_firmware_update_;
  /// The calls the controller gets: the radio, the radio-work question, the busy state, the confirmation timeout and
  /// the result event.
  BridgeFirmwareUpdateHub make_bridge_firmware_update_hub_();
#endif
#ifdef IOHOME_LR1121_FIRMWARE_UPDATE
  /// Orchestrates the compile-gated LR1121 transceiver-firmware-update feature
  /// (lr1121_firmware_update_controller.cpp): boot-time bootloader read, cached flash verdict,
  /// two-press confirmation window, and the button-triggered flash/bootloader-rewrite sequences.
  /// Guarded member AND guarded initializer — an unguarded initializer for a guarded member is the
  /// classic way this breaks only under make firmware-test.
  Lr1121FirmwareUpdateController lr1121_firmware_update_;
#endif
  /// Subscribers to the per-command 1W report; one per "Last 1W Command" sensor.
  std::vector<OneWayCommandReportFn> oneway_report_callbacks_;
  std::vector<HeaterWriteReportFn>
      heater_write_report_callbacks_;  ///< Subscribers to the reports of queued heater writes.
  /// One subscriber to the presses of a set of remotes (add_oneway_press_callback()).
  struct OneWayPressSubscription {
    std::vector<std::string> senders;  ///< Source addresses the subscriber wants.
    OneWayPressFn callback;            ///< Invoked once per press of one of them.
  };
  /// Subscribers to remote presses; one per one-way cover that lists `follows:` senders.
  std::vector<OneWayPressSubscription> oneway_press_subscriptions_;
};

// ----------------------------------------------------------------------------
// Test-visible helpers (inline for host unit tests)
// ----------------------------------------------------------------------------

/// Format a position float as a human‑readable string (e.g. "50%", "unknown").
/// @param pos Position value (0–100 or UNKNOWN_POSITION).
/// @return String like "50%" or "unknown".
inline std::string format_position(float pos) {
  if (pos == UNKNOWN_POSITION) {
    return "unknown";
  }
  char buf[POSITION_TEXT_BUFFER_SIZE];
  snprintf(buf, sizeof(buf), "%.0f%%", pos);
  return buf;
}

}  // namespace home_io_control
}  // namespace esphome
