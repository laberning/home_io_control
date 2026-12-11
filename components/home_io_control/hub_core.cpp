/// @file hub_core.cpp
/// @brief Component lifecycle and main-loop scheduling.
/// @ingroup hioc_hub
///
/// The core file owns the parts of IOHomeControlComponent that are primarily about
/// runtime orchestration rather than protocol interpretation:
/// - hardware/radio setup,
/// - main loop scheduling,
/// - device registry and callback fan-out.
///
/// Protocol exchange, pairing, inbound status handling, and outbound operations live
/// in dedicated translation units so this file remains the place to understand how the
/// component is brought up and driven over time.

#include "hub_event_fields.h"
#include "esphome/core/application.h"
#include "hub_internal.h"
#include "decisions_channel.h"
#include "decisions_exchange.h"

#include "proto_device_kinds.h"
#include "radio_sx1276.h"
#include "radio_sx1262.h"
#include "radio_lr1121.h"
#ifdef IOHOME_BRIDLE
#include "radio_bridle.h"
#include "radio_io2g4_phy.h"
#include "radio_io868_gfsk_phy.h"
#endif
#include "tuning_config.h"
#include "tuning_registry.h"

#include "esphome/core/helpers.h"
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif

#include <algorithm>
#include <array>
#include <cinttypes>
#include <new>
#include <variant>
#include <vector>

namespace esphome {
namespace home_io_control {

namespace {

/// Room for "3FF" and the terminator: an enrollment class is a ten-bit node type.
constexpr size_t ENROLLMENT_CLASS_HEX_BUFFER_SIZE = 8;

/// ESPHome's blocking-warning threshold for this component, in the unit of
/// Component::warn_if_blocking_over_: centiseconds in a uint8_t. 250 cs = 2.5 s, the exchange
/// budget (EXCHANGE_TOTAL_BUDGET_MS): a normal exchange blocks for a few hundred milliseconds and
/// setup() for the radio init, so only a block longer than a whole exchange is worth a warning.
constexpr uint8_t BLOCKING_WARNING_THRESHOLD_CS = 250;

/// Room for the io channels the Wi-Fi hint names: up to three "2450 MHz" entries joined by " and ", and the terminator.
constexpr size_t WIFI_HINT_CHANNELS_BUFFER_SIZE = 48;

/// Random number for the periodic polls' jitter. ESPHome's random_uint32() on firmware, a settable
/// value in host tests.
uint32_t poll_jitter_random() { return random_uint32(); }

/// Boot-log wording for whether a 1W identity mirrors open/close/position, and who decided it.
const char *oneway_inverted_label(const OneWayControllerIdentity &identity) {
  if (!effective_inverted(identity))
    return "no";
  return has_invert_override(identity) ? "yes (configured)" : "yes (from kind)";
}

}  // namespace

static const char *const TAG = detail::TAG;

// === Setup ===

/// Initialize the IO‑Homecontrol component and radio hardware.
///
/// This is the main setup entry point called by ESPHome during startup.
/// The sequence:
///   1. Parse node_id and system_key from hex strings (fails early if malformed).
///   2. Initialize the SPI bus via spi_setup() when there is one (a bridge has none).
///   3. Construct the driver named by the required `radio_type` YAML field
///      ("sx1276", "sx1262", "lr1121" or, in a build configured for it, "bridle").
///   4. Allocate the appropriate RadioDriver (SX1276 needs DIO0; SX1262/LR1121 need BUSY+DIO1,
///      DIO1 carrying the LR1121's DIO9 IRQ line).
///   5. Call radio_->init() which performs chip reset, calibration, and register configuration.
///   6. Enter normal loop() operation with radio in RX mode.
///
/// @note setup() raises ESPHome's blocking-warning threshold (warn_if_blocking_over_) for this
///       component to 2.5 s, because radio init and every exchange exceed the default 30–50 ms.
void IOHomeControlComponent::setup() {
  // IO-homecontrol exchanges are intentionally blocking and often take a few hundred
  // milliseconds, so warn only past a whole exchange budget (the field is in centiseconds).
  this->warn_if_blocking_over_ = BLOCKING_WARNING_THRESHOLD_CS;
#ifdef IOHOME_UNSAFE_LOG_KEY_MATERIAL
  // Loud, unconditional, every-boot warning so a build left with this flag on by accident can
  // never stay quiet about it — see log_frame.h::render_frame_hex_redacted() for the full
  // rationale and safe-use rules.
  ESP_LOGE(detail::TAG, "########################################");
  ESP_LOGE(detail::TAG, "IOHOME_UNSAFE_LOG_KEY_MATERIAL IS ENABLED -- FRAME LOGS EXPOSE YOUR SYSTEM KEY");
  ESP_LOGE(detail::TAG, "This build is NOT safe to run normally or share logs from. Rebuild without this");
  ESP_LOGE(detail::TAG, "flag as soon as you are done capturing.");
  ESP_LOGE(detail::TAG, "########################################");
#endif
  ESP_LOGI(detail::TAG, "Initializing...");
  if (!hex_to_bytes(this->node_id_str_, this->node_id_, NODE_ID_SIZE) ||
      !hex_to_bytes(this->system_key_str_, this->system_key_, AES_KEY_SIZE)) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) — ESPHome's own LOG_STR() macro.
    this->mark_failed(LOG_STR("Invalid node_id or system_key configuration"));
    return;
  }

  // Open the 1W identities' persistent sequence counters. Not done from the generated
  // add_oneway_controller() wiring, which runs before preferences are usable.
  this->oneway_transmitter_.setup();
  this->oneway_transmitter_.set_command_report_callback([this](const OneWayCommandReport &report) {
    this->follow_own_oneway_command_(report);
    for (const auto &callback : this->oneway_report_callbacks_)
      callback(report);
  });

  // A UART-attached radio (bridle) has no spi: bus, so there is no SPI parent to register with;
  // SPIClient::spi_setup() would dereference it.
  if (this->parent_ != nullptr)
    this->spi_setup();

  const char *chip_name_for_log = nullptr;
  this->radio_ = this->select_and_construct_radio_(&chip_name_for_log);
  if (this->radio_ == nullptr) {
    this->radio_failure_reason_ = "no driver for radio_type '" + this->radio_type_ +
                                  "' (a required pin is missing, the type is unrecognized, or allocation failed)";
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) — ESPHome's own LOG_STR() macro.
    this->mark_failed(LOG_STR("Radio driver setup failed (see 'Radio setup failed' in the config dump)"));
    return;
  }
  // Entities register their devices after this setup() (hub priority HARDWARE), so a device that declares no
  // `low_power:` finds the band's default already in place.
  this->registry_.set_low_power_default(this->radio_->band().low_power_by_default);
  this->radio_->set_state_listener(this);

#ifdef IOHOME_LR1121_FIRMWARE_UPDATE
  // Boot-time bootloader-version excursion — deliberately before
  // init(): nothing has configured the radio yet, so this costs one extra chip reset and needs no
  // reboot afterward, unlike every other bootloader excursion this feature performs.
  this->run_lr1121_boot_time_bootloader_read_();
#endif

  if (!this->radio_->init()) {
    // Read before the delete: failure_reason() is a member call on the driver.
    const char *const driver_reason = this->radio_->failure_reason();
    this->radio_failure_reason_ =
        driver_reason != nullptr ? driver_reason : "driver init failed without a recorded cause";
    delete this->radio_;
    this->radio_ = nullptr;
#ifdef IOHOME_LR1121_FIRMWARE_UPDATE
    // Cache the verdict even on a failed init() — a null radio_ is exactly the case
    // trigger_lr1121_firmware_update()'s guard 0 still allows an attempt for (reflashing is the
    // recovery), and it needs a cached "installed version unknown" verdict to route through.
    this->cache_lr1121_flash_verdict_();
#endif
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) — ESPHome's own LOG_STR() macro.
    this->mark_failed(LOG_STR("Radio hardware initialization failed (see 'Radio setup failed' in the config dump)"));
    return;
  }

#ifdef IOHOME_LR1121_FIRMWARE_UPDATE
  this->cache_lr1121_flash_verdict_();
#endif

  this->start_initialized_radio_(chip_name_for_log);
}

void IOHomeControlComponent::start_initialized_radio_(const char *chip_name) {
  this->convert_legacy_preamble_bytes_();
  if (!this->radio_->accepts_tuning(this->tuning_)) {
    // The driver's log line names the value and the limit; a wake-up is never shortened without saying so.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) — ESPHome's own LOG_STR() macro.
    this->mark_failed(LOG_STR("The radio cannot carry the configured tuning (see the line above)"));
    return;
  }
  this->initialized_ = true;
  this->register_management_actions_();
  this->exchange_engine_.reset_hop_timestamp();
  this->apply_tuning_to_radio_();
  if (this->tuning_.active) {
    std::string const snapshot = tuning_config_full_snapshot(this->tuning_);
    ESP_LOGI(detail::TAG, "%s", snapshot.c_str());
  }
  ESP_LOGI(detail::TAG, "Radio initialized (%s), Node ID: %s", chip_name, this->node_id_str_.c_str());
  this->radio_state_dirty_ = true;  // the first loop() pass reports the state the radio starts in
}

// See the declaration in hub_core.h for the full contract. `radio_type_` is one of "lr1121",
// "sx1262", "sx1276" or (in a build configured for it) "bridle" — the YAML schema requires the field and
// validates it against exactly those values, so the fallthrough below is unreachable in a config-driven
// build and exists only to fail loudly rather than guess if this method is ever called some other way.
RadioDriver *IOHomeControlComponent::select_and_construct_radio_(const char **chip_name_out) {
  if (this->radio_type_ == "lr1121") {
    *chip_name_out = "LR1121";
    if (this->busy_pin_ == nullptr || this->dio1_pin_ == nullptr) {
      ESP_LOGE(detail::TAG, "LR1121 requires busy_pin and dio1_pin (dio1_pin carries the chip's DIO9 IRQ line)");
      return nullptr;
    }
    auto *radio = new (std::nothrow)
        RadioLR1121(this, this->rst_pin_, this->dio1_pin_, this->busy_pin_, this->tx_power_, this->tcxo_voltage_);
    if (radio == nullptr)
      ESP_LOGE(detail::TAG, "Failed to allocate LR1121 radio driver");
    return radio;
  }

  if (this->radio_type_ == "sx1262") {
    *chip_name_out = "SX1262";
    if (this->busy_pin_ == nullptr || this->dio1_pin_ == nullptr) {
      ESP_LOGE(detail::TAG, "SX1262 requires busy_pin and dio1_pin");
      return nullptr;
    }
    auto *radio = new (std::nothrow)
        RadioSX1262(this, this->rst_pin_, this->dio1_pin_, this->busy_pin_, this->tx_power_, this->tcxo_voltage_,
                    this->fem_en_pin_, this->vfem_pin_, this->fem_pa_pin_, this->fem_profile_);
    if (radio == nullptr)
      ESP_LOGE(detail::TAG, "Failed to allocate SX1262 radio driver");
    return radio;
  }

  if (this->radio_type_ == "sx1276") {
    *chip_name_out = "SX1276";
    if (this->dio0_pin_ == nullptr) {
      ESP_LOGE(detail::TAG, "SX1276 requires dio0_pin");
      return nullptr;
    }
    auto *radio = new (std::nothrow)
        RadioSX1276(this, this->rst_pin_, this->dio0_pin_, this->dio4_pin_, this->tx_power_, this->pa_pin_);
    if (radio == nullptr)
      ESP_LOGE(detail::TAG, "Failed to allocate SX1276 radio driver");
    return radio;
  }

#ifdef IOHOME_BRIDLE
  if (this->radio_type_ == "bridle") {
    *chip_name_out = "Bridle";
    if (!this->uart_stream_.has_uart()) {
      ESP_LOGE(detail::TAG, "radio_type: bridle requires uart_id (the UART the co-processor is wired to)");
      return nullptr;
    }
    // The one place that names a band's profile: everything above RadioDriver reads the band the driver describes.
    const bridle::BridlePhy &phy = this->bridle_band_ == "io_868"
                                       ? static_cast<const bridle::BridlePhy &>(bridle::io868_gfsk_phy())
                                       : static_cast<const bridle::BridlePhy &>(bridle::io2g4_phy());
    auto *radio = new (std::nothrow) RadioBridle(&this->uart_stream_, phy, this->rst_pin_, this->bridle_tx_power_dbm_);
    if (radio == nullptr) {
      ESP_LOGE(detail::TAG, "Failed to allocate Bridle radio driver");
      return nullptr;
    }
    radio->set_trace(this->bridle_trace_);
    return radio;
  }
#endif

  *chip_name_out = "unknown";
  ESP_LOGE(detail::TAG, "Unrecognized radio_type '%s'", this->radio_type_.c_str());
  return nullptr;
}

// === Tuning layer ===

/// Apply the current tuning configuration to the active radio driver.
///
/// Only chip-specific parameters are forwarded; the rest are consumed by the
/// pairing flow and LBT logic. This is called once at the end of setup() and
/// again whenever a UI-driven change modifies a radio parameter.
void IOHomeControlComponent::apply_tuning_to_radio_() {
  if (this->radio_ == nullptr)
    return;
  this->radio_->apply_tuning(this->tuning_);
}

/// @brief Turn the deprecated byte-denominated preamble keys into the durations they give on this radio.
///
/// Runs once, after the radio exists and before the first transmit. Python hands over each legacy
/// key that applies to the board (`tuning.legacy_preamble_bytes`); the duration it has always lasted
/// on this radio is the driver's to compute (ADR 0097), so the byte value keeps its meaning and no
/// chip name appears here. A legacy wake-up value below WAKE_PREAMBLE_MIN_MS is raised to it, the floor
/// of `low_power_wake_ms`. A legacy discovery preamble also marks the discovery preamble as set.
void IOHomeControlComponent::convert_legacy_preamble_bytes_() {
  if (this->radio_ == nullptr)
    return;
  const TuningConfig::LegacyPreambleBytes &legacy = this->tuning_.legacy_preamble_bytes;
  const RadioDriver &radio = *this->radio_;
  if (legacy.low_power_wake != 0) {
    // The byte range starts at 1024 bytes, about 213 ms on some radios: below the 300 ms floor of
    // `low_power_wake_ms`, under which a preamble no longer counts as a wake-up (is_wake_preamble_ms()).
    // Raise it to the floor so the old key still gives a wake-up burst.
    const float converted = radio.preamble_ms_for_bytes(legacy.low_power_wake);
    this->tuning_.low_power_wake_ms = std::max(converted, WAKE_PREAMBLE_MIN_MS);
    if (converted < WAKE_PREAMBLE_MIN_MS) {
      ESP_LOGW(detail::TAG,
               "tuning low_power_wake_preamble: %u bytes are %.0f ms on this radio, shorter than a wake-up; "
               "raised to %.0f ms",
               legacy.low_power_wake, static_cast<double>(converted), static_cast<double>(WAKE_PREAMBLE_MIN_MS));
    }
  }
  if (legacy.start != 0)
    this->tuning_.start_preamble_ms = radio.preamble_ms_for_bytes(legacy.start);
  if (legacy.response != 0)
    this->tuning_.response_preamble_ms = radio.preamble_ms_for_bytes(legacy.response);
  if (legacy.cold_broadcast_reply != 0)
    this->tuning_.cold_broadcast_reply_preamble_ms = radio.preamble_ms_for_bytes(legacy.cold_broadcast_reply);
  if (legacy.discovery != 0) {
    this->tuning_.pairing_discovery_preamble_ms = radio.preamble_ms_for_bytes(legacy.discovery);
    this->tuning_.pairing_discovery_preamble_set = true;
  }
}

/// Warn when `low_power_wake_ms` is longer than a Somfy one-way receiver was seen to obey.
///
/// See the declaration in hub_core.h. The first identity in declaration order that qualifies is named, so a setup
/// with several gets one line, not one per identity.
void IOHomeControlComponent::warn_if_wake_too_long_for_oneway_() const {
  const float wake_ms = this->tuning_.low_power_wake_ms;
  for (const OneWayControllerIdentity &identity : this->oneway_controllers().all()) {
    if (!decisions::wake_up_too_long_for(identity, wake_ms))
      continue;
    ESP_LOGW(detail::TAG,
             "low_power_wake_ms %.0f ms: one-way identity '%s' sends a wake-up copy that long, and a Somfy one-way "
             "receiver ignored most commands from %.0f ms in a bench run. Set low_power_wake_ms to %.0f or less, or "
             "low_power: false for a mains-powered receiver",
             static_cast<double>(wake_ms), identity.id.c_str(), static_cast<double>(ONEWAY_WAKE_IGNORED_FROM_MS),
             static_cast<double>(LOW_POWER_WAKE_MS));
    return;
  }
}

/// Update a numeric tuning parameter from a Home Assistant `number` entity.
///
/// Parses the parameter name and applies the new value to the in-memory tuning
/// configuration. Radio-affecting parameters are forwarded to the active driver
/// immediately; the change is logged in YAML-compatible form so it can be copied
/// back into the configuration file.
bool IOHomeControlComponent::update_tuning_number(const std::string &name, float value) {
  const TuningNumberParam *param = find_tuning_number(name);
  if (param == nullptr) {
    ESP_LOGW(detail::TAG, "Unknown tuning number parameter: %s", name.c_str());
    return true;
  }
  const float previous = param->get(this->tuning_);
  param->set(this->tuning_, value);
  if (this->radio_ != nullptr && !this->radio_->accepts_tuning(this->tuning_)) {
    param->set(this->tuning_, previous);  // the driver has said why
    return false;
  }
  if (param->applies_to_radio)
    this->apply_tuning_to_radio_();
  ESP_LOGI(detail::TAG, "%s", tuning_update_log_line(name, format_tuning_number(value)).c_str());
  if (name == "low_power_wake_ms")
    this->warn_if_wake_too_long_for_oneway_();
  return true;
}

/// Update a select tuning parameter from a Home Assistant `select` entity.
///
/// Parses the selected option string and applies it to the in-memory tuning
/// configuration. Radio-affecting parameters are forwarded to the active driver
/// immediately; the change is logged in YAML-compatible form.
void IOHomeControlComponent::update_tuning_select(const std::string &name, const std::string &value) {
  const TuningSelectParam *param = find_tuning_select(name);
  if (param == nullptr) {
    ESP_LOGW(detail::TAG, "Unknown tuning select parameter: %s", name.c_str());
    return;
  }
  // Radio-affecting parameters re-apply only when the option string actually parsed; the
  // update is still logged for any known parameter, matching the original dispatch.
  if (param->set(this->tuning_, value) && param->applies_to_radio)
    this->apply_tuning_to_radio_();
  ESP_LOGI(detail::TAG, "%s", tuning_update_log_line(name, value).c_str());
}

/// Return the current value of a numeric tuning parameter.
///
/// Mirror of update_tuning_number(); used by IOHomeTuningNumber::setup() to publish
/// the boot-time value so the Home Assistant slider reflects the active configuration
/// (default or YAML override) without restating any default on the Python side.
float IOHomeControlComponent::get_tuning_number_value(const std::string &name) const {
  const TuningNumberParam *param = find_tuning_number(name);
  if (param == nullptr) {
    ESP_LOGW(detail::TAG, "Unknown tuning number parameter: %s", name.c_str());
    return 0.0F;
  }
  return param->get(this->tuning_);
}

/// Return the current option string of a select tuning parameter.
///
/// Mirror of update_tuning_select(); used by IOHomeTuningSelect::setup() to publish the
/// boot-time option so the Home Assistant dropdown reflects the active configuration. The
/// returned strings match the YAML/UI option labels exactly. The command list is returned
/// as a comma-separated preset string (e.g. "0x28,0x2E") matching the dropdown options.
std::string IOHomeControlComponent::get_tuning_select_value(const std::string &name) const {
  const TuningSelectParam *param = find_tuning_select(name);
  if (param == nullptr) {
    ESP_LOGW(detail::TAG, "Unknown tuning select parameter: %s", name.c_str());
    return "";
  }
  return param->get(this->tuning_);
}

// === Protocol send/receive (thin wrappers delegating to ExchangeEngine) ===

/// Delegate channel hop to ExchangeEngine (which owns last_hop_us_).
void IOHomeControlComponent::hop_frequency_() { this->exchange_engine_.hop_frequency(); }

/// Delegate LBT transmit to ExchangeEngine, with busy_ held (with_busy_()).
bool IOHomeControlComponent::transmit_frame_(const IoFrame &frame, uint32_t freq, uint16_t preamble) {
  return this->with_busy_([&] { return this->exchange_engine_.transmit_frame(frame, freq, preamble); });
}

bool IOHomeControlComponent::radio_work_running() const {
  return this->busy_ || this->management_actions_.operation_owns_radio();
}

#ifdef IOHOME_BRIDGE_FIRMWARE_UPDATE
void IOHomeControlComponent::trigger_bridge_firmware_update() {
  if (this->radio_work_running()) {
    ESP_LOGW(detail::TAG, "Bridge firmware update: radio work is running, ignoring press");
    return;
  }
  this->bridge_firmware_update_.press();
}

#endif

#if defined(IOHOME_BRIDGE_FIRMWARE_UPDATE) || defined(IOHOME_LR1121_FIRMWARE_UPDATE)
void IOHomeControlComponent::publish_firmware_update_result_(const char *action, bool success,
                                                             const std::string &message) {
  if (success) {
    ESP_LOGI(detail::TAG, "%s: %s", action, message.c_str());
  } else {
    ESP_LOGE(detail::TAG, "%s failed: %s", action, message.c_str());
  }
  if (!this->hub_events_.wanted(HubEventKind::ACTION_RESULT))
    return;
  ManagementActionResult result;
  result.action = action;
  result.success = success;
  result.message = message;
  this->hub_events_.emit(HubEventKind::ACTION_RESULT, detail::build_action_result_data(result));
}
#endif

#ifdef IOHOME_BRIDGE_FIRMWARE_UPDATE
BridgeFirmwareUpdateHub IOHomeControlComponent::make_bridge_firmware_update_hub_() {
  BridgeFirmwareUpdateHub hub;
  hub.radio = [this]() { return this->radio_; };
  hub.radio_work_running = [this]() { return this->radio_work_running(); };
  hub.with_busy = [this](const std::function<void()> &work) { this->with_busy_(work); };
  // The controller is the self key of the scheduler timeout (its own, apart from the hub's); the controller guards a
  // stale expiry itself.
  hub.arm_timeout = [this](uint32_t ms, std::function<void()> on_expiry) {
    App.scheduler.set_timeout(static_cast<const void *>(&this->bridge_firmware_update_), ms, std::move(on_expiry));
  };
  hub.report = [this](bool success, const std::string &message) {
    this->publish_firmware_update_result_(ACTION_UPDATE_BRIDGE_FIRMWARE, success, message);
  };

  return hub;
}
#endif

#ifdef IOHOME_LR1121_FIRMWARE_UPDATE
void IOHomeControlComponent::trigger_lr1121_firmware_update() {
  if (this->radio_work_running()) {
    ESP_LOGW(detail::TAG, "LR1121 firmware update: radio work is running, ignoring press");
    return;
  }
  this->lr1121_firmware_update_.trigger();
}
#endif

/// Delegate outbound exchange to ExchangeEngine, with busy_ held, and refuse it while other radio work runs.
ExchangeOutcome IOHomeControlComponent::send_and_receive_(const IoFrame &request, IoFrame &response, uint32_t freq,
                                                          const decisions::AttemptRequest &attempts) {
  // The one place every hub exchange starts from, so the one place the rule is enforced (ADR 0141): an exchange never
  // opens inside other radio work. Nothing is sent and nothing is recorded: the device was never asked.
  //
  // Nothing reaches this in normal operation, which is why a refusal is a fault of the hub and logged as one. An
  // exchange starts in two ways only: the loop runs a queued operation or a due poll, or a scheduler timeout runs a
  // transfer reader's step, each only while the hub is not busy (a hub action runs from start to end inside one call,
  // so none is open when the loop or the scheduler runs); or a hub action calls into the hub, and
  // ManagementActions::dispatch_() refuses an action while radio work or another action runs.
  // An ESPHome automation that fires in the middle of an exchange can only queue a command or start an action, and
  // the action is refused there. The hub's direct methods are not public (ADR 0143).
  if (this->radio_work_running()) {
    ESP_LOGE(detail::TAG,
             "Exchange with device %s refused: other radio work is running, nothing was sent. This is a fault of the "
             "hub, please report it",
             node_id_to_string(request.dst).c_str());
    return ExchangeOutcome::REFUSED;
  }
  // Restored rather than cleared, as with_busy_() does.
  const bool was_busy = this->busy_;
  this->busy_ = true;
  // The read at a cover's predicted end leads with the wake-up preamble: the cover has come to rest
  // by its own count, and a resting receiver hears only that one. The override also takes the wake
  // belief out of the exchange, which would lead short while the moving evidence is still fresh.
  const uint16_t preamble_override = (attempts.wake_preamble_first && (request.ctrl1 & CTRL1_LOW_POWER) != 0)
                                         ? this->exchange_engine_.wake_preamble()
                                         : 0;
  ExchangeOptions options{attempts};
  options.preamble_override = preamble_override;
  ExchangeOutcome const outcome = this->exchange_engine_.send_and_receive(request, response, freq, options);
  this->busy_ = was_busy;
  // Every exchange ends here, so a heater or water heater write moves the catch-up read of a
  // linked-remote burst like any other (ADR 0080, ADR 0082); a no-op while no burst is open.
  this->poll_policy_.on_exchange_ended(millis(), this->tuning_.remote_activity_catchup_poll_ms);
  return outcome;
}

/// Delegate inbound authentication to ExchangeEngine, with busy_ held (with_busy_()).
bool IOHomeControlComponent::authenticate_request_(const IoFrame &request, uint32_t freq) {
  return this->with_busy_([&] { return this->exchange_engine_.authenticate_request(request, freq); });
}

void IOHomeControlComponent::notify_device_update_(const std::string &id) { this->registry_.notify(id); }

HeaterControllerHub IOHomeControlComponent::make_heater_controller_hub_() {
  HeaterControllerHub hub;
  // A heater exchange keeps the shared bookkeeping but schedules no poll backoff: the heater poll runs its own
  // failure ladder (retry_after_fail_ms = 0).
  hub.exchange = [this](const std::string &device_id, const IoFrame &request, IoFrame &response, uint8_t max_tries) {
    switch (this->exchange_and_record_(device_id, request, response, {false, 0, max_tries})) {
      case RequestResult::REPLY:
        return HeaterExchangeResult::REPLY;
      case RequestResult::FAILED:
      case RequestResult::ACCEPTED_NO_PAYLOAD:
      case RequestResult::UNCONFIRMED:
      case RequestResult::ERROR_REPLY:
        break;
    }
    return HeaterExchangeResult::NO_REPLY;
  };
  hub.execute = [this](const std::string &device_id, const char *action, const HeaterExecuteAcceptsFn &accepts,
                       const char *rejection_profile, const HeaterExecuteBuildFn &build, HeaterExecuteKind kind) {
    const ExecuteRequestSpec spec{action, false};
    return decisions::heater_step_result_of(
        kind == HeaterExecuteKind::WITH_ROLLBACK
            ? this->actuators_.run_execute_operation(device_id, spec, accepts, rejection_profile, build)
            : this->actuators_.try_execute_operation(device_id, spec, accepts, rejection_profile, build));
  };
  hub.status_read = [this](const std::string &device_id, const IoFrame &request, uint32_t retry_after_fail_ms,
                           uint8_t max_tries) {
    return this->execute_request_and_update_(device_id, request, false, retry_after_fail_ms, max_tries);
  };
  // set_timeout() is protected on the real ESPHome Component, so the lambda defined here is the legitimate caller.
  hub.poll_backoff = [this](const std::string &device_id, bool auth_like) {
    this->schedule_background_poll_backoff_(device_id, auth_like);
  };
  hub.wall_clock = [this]() { return this->time_source_ ? this->time_source_() : std::optional<HeaterClock>{}; };
  hub.set_timeout_by_id = [this](uint32_t id, uint32_t delay_ms, std::function<void()> callback) {
    this->set_timeout(id, delay_ms, std::move(callback));
  };
  hub.queue_status_request = [this](const std::string &device_id) { this->queue_request_device_status(device_id); };
  // The write of a data-object entry runs its session through the same recorded exchange as a transfer read (ADR 0152).
  hub.transfer_exchange = [this](const std::string &device_id, const IoFrame &request, IoFrame &response) {
    return this->exchange_recorded_(device_id, request, response);
  };
  hub.transfer_device_in_use = [this](const std::string &device_id) {
    return this->transfer_reader_.device_in_use(device_id);
  };
  hub.read_data_object = [this](const std::string &device_id, DeviceReading reading, bool twice) {
    const std::string key = device_reading_key(device_id, reading);
    // A reading that the device has no schedule for has no entity to show it, so a read of it would only hold the
    // device's transport.
    if (std::ranges::find(this->device_reading_polls_, key, &DeviceReadingPoll::key) ==
        this->device_reading_polls_.end())
      return false;
    if (twice)
      this->read_back_twice_keys_.insert(key);
    return this->request_device_reading_(device_id, reading);
  };
  return hub;
}

ActuatorControllerHub IOHomeControlComponent::make_actuator_controller_hub_() {
  ActuatorControllerHub hub;
  hub.exchange_and_update = [this](const std::string &device_id, const IoFrame &request, bool warn_on_no_response,
                                   uint32_t retry_after_fail_ms, const decisions::AttemptRequest &attempts,
                                   IoFrame *reply_out) {
    return this->exchange_and_update_(device_id, request, warn_on_no_response, retry_after_fail_ms, attempts,
                                      reply_out);
  };
  hub.begin_status_poll_tracking = [this](const std::string &device_id, uint32_t initial_delay_ms) {
    this->begin_status_poll_tracking_(device_id, initial_delay_ms);
  };
  hub.arm_confirmation_poll = [this](const std::string &device_id, bool for_stop) {
    this->arm_execute_confirmation_poll_(device_id, for_stop);
  };
  hub.poll_backoff = [this](const std::string &device_id) {
    this->schedule_background_poll_backoff_(device_id, this->exchange_engine_.get_debug().saw_challenge);
  };
  hub.automatic_move_answered = [this](const std::string &device_id, const CommandAnswer &answer) {
    this->note_automatic_move_answer_(device_id, answer);
  };
  return hub;
}

ManagementActionsHub IOHomeControlComponent::make_management_actions_hub_() {
  ManagementActionsHub hub;
  hub.radio_work_running = [this]() { return this->radio_work_running(); };
  hub.probes.probes_enabled = [this]() { return this->diagnostic_probes_enabled(); };
  hub.probes.radio = [this]() { return this->get_radio(); };
  hub.probes.record_reply_event = [this](const IoFrame &reply) { return this->record_probe_reply_event(reply); };
  hub.probes.exchange = [this](const std::string &device_id, const IoFrame &request, IoFrame &response) {
    return this->exchange_recorded_(device_id, request, response);
  };
  hub.probes.transfer_open_to = [this](const std::string &device_id) { return this->transfer_open_to(device_id); };
  hub.read_device_name = [this](const std::string &device_id) { return this->actuators_.read_name(device_id); };
  // The heater controller is the one place that runs a register write or read (ADR 0143).
  hub.write_heating_register = [this](const std::string &device_id, DeviceRegister fn, float value) {
    return this->heater_controller_.send_heating_command(device_id, fn, value);
  };
  hub.read_heating_register = [this](const std::string &device_id, DeviceRegister fn, float *value_out,
                                     uint8_t max_tries) {
    return this->heater_controller_.read_heating_register(device_id, fn, value_out, max_tries);
  };
  hub.pair_declared_device = [this](const std::string &device_id) { return this->pair_declared_device_(device_id); };
  hub.pull_key_from = [this](const uint8_t *controller) { return this->pull_key_from_(controller); };
  hub.queue_set_device_position_automatic = [this](const std::string &device_id, uint8_t position) {
    return this->queue_set_device_position_automatic(device_id, position);
  };
  hub.queue_set_favorite_position = [this](const std::string &device_id, uint8_t position) {
    return this->queue_set_favorite_position(device_id, position);
  };
  hub.queue_clear_favorite_position = [this](const std::string &device_id) {
    return this->queue_clear_favorite_position(device_id);
  };
  hub.queue_device_command = [this](const std::string &device_id, CoverCommand cmd) {
    return this->queue_device_command(device_id, cmd);
  };
  hub.add_cover_operation_report_callback = [this](CoverOperationReportFn callback) {
    this->cover_operation_report_callbacks_.push_back(std::move(callback));
  };
  hub.oneway_identities = [this]() -> const OneWayControllerRegistry & { return this->oneway_controllers(); };
  hub.send_oneway_position = [this](const std::string &controller_id, uint8_t position) {
    this->send_oneway_position(controller_id, position);
  };
  hub.send_oneway_unenroll = [this](const std::string &controller_id) { this->send_oneway_unenroll(controller_id); };
  hub.peek_oneway_sequence = [this](const std::string &controller_id, uint16_t &out) {
    return this->oneway_transmitter_.peek_sequence(controller_id, out);
  };
  hub.seed_oneway_sequence = [this](const std::string &controller_id, uint16_t value) {
    return this->oneway_transmitter_.seed_sequence(controller_id, value);
  };
  return hub;
}

TransferReaderHub IOHomeControlComponent::make_transfer_reader_hub_() {
  TransferReaderHub hub;
  // set_timeout() is protected on the real ESPHome Component, so the lambda defined here is the legitimate caller.
  hub.set_timeout = [this](const char *name, uint32_t delay_ms, std::function<void()> callback) {
    this->set_timeout(name, delay_ms, std::move(callback));
  };
  hub.background_radio_allowed = [this]() { return this->background_radio_allowed_(); };
  hub.find_device = [this](const std::string &device_id) -> const IoDevice * { return this->get_device(device_id); };
  hub.exchange = [this](const std::string &device_id, const IoFrame &request, IoFrame &response) {
    return this->exchange_recorded_(device_id, request, response);
  };
  return hub;
}

RecordedAnswer IOHomeControlComponent::exchange_recorded_(const std::string &device_id, const IoFrame &request,
                                                          IoFrame &response) {
  const RequestResult result =
      this->exchange_and_record_(device_id, request, response, {false, 0, EXCHANGE_RETRY_COUNT});
  if (result == RequestResult::REPLY) {
    // A plain reply is not stamped by the exchange (a status reply gets it from the status decoder, which a
    // transfer answer never reaches), so a device that answers still counts as heard.
    if (IoDevice *dev = this->registry_.get(device_id); dev != nullptr) {
      detail::update_link_health(*dev, this->radio_);
      this->notify_device_update_(device_id);
    }
  }
  switch (result) {
    case RequestResult::REPLY:
    case RequestResult::ERROR_REPLY:
      return RecordedAnswer::REPLY;
    case RequestResult::ACCEPTED_NO_PAYLOAD:
    case RequestResult::UNCONFIRMED:  // only a CMD_EXECUTE ends so; a read never does
      return RecordedAnswer::ACCEPTED_NO_REPLY;
    case RequestResult::FAILED:
      break;
  }
  return RecordedAnswer::SILENT;
}

// === Device management ===

void IOHomeControlComponent::set_device_status_poll_interval(const std::string &device_id, uint32_t poll_interval_ms) {
  if (this->get_device(device_id) == nullptr)
    return;
  this->poll_policy_.set_interval(device_id, poll_interval_ms);
}

PeriodicPollPolicy &IOHomeControlComponent::periodic_poll_policy_(PeriodicPoll poll) {
  // Indexed by PeriodicPoll.
  static constexpr PeriodicPollPolicy IOHomeControlComponent::*const SCHEDULES[] = {
      &IOHomeControlComponent::status_refresh_policy_,
      &IOHomeControlComponent::device_reading_poll_policy_,
      &IOHomeControlComponent::automation_lock_read_policy_,
  };
  return this->*SCHEDULES[static_cast<size_t>(poll)];
}

void IOHomeControlComponent::set_periodic_poll_interval_(PeriodicPoll poll, const std::string &device_id,
                                                         uint32_t interval_ms) {
  if (this->get_device(device_id) == nullptr)
    return;
  this->periodic_poll_policy_(poll).set_interval(device_id, interval_ms, millis(), poll_jitter_random());
}

void IOHomeControlComponent::set_device_status_refresh_interval(const std::string &device_id, uint32_t interval_ms) {
  this->set_periodic_poll_interval_(PeriodicPoll::STATUS_REFRESH, device_id, interval_ms);
}

std::string IOHomeControlComponent::device_reading_key(const std::string &device_id, DeviceReading reading) {
  return device_id + "/" + std::to_string(static_cast<unsigned>(reading));
}

void IOHomeControlComponent::set_device_reading_poll_interval(const std::string &device_id, DeviceReading reading,
                                                              uint32_t interval_ms) {
  const IoDevice *dev = this->get_device(device_id);
  const DeviceReadingRow *row = find_device_reading(reading);
  if (dev == nullptr || row == nullptr || !reading_is_scheduled(*row))
    return;
  const bool data_object = std::holds_alternative<DataObjectSource>(row->source);
  if (!device_can_have_reading(*dev, *row)) {
    ESP_LOGW(TAG, "Device %s lacks the capability of the %s reading, which is not read", device_id.c_str(), row->name);
    return;
  }
  const std::string key = device_reading_key(device_id, reading);
  const bool known = std::ranges::any_of(this->device_reading_polls_,
                                         [&key](const DeviceReadingPoll &poll) { return poll.key == key; });
  if (!known && interval_ms != 0)
    this->device_reading_polls_.push_back({key, device_id, reading});
  // A data-object read holds the device for seconds: its first read waits for the boot burst to pass, then follows the
  // interval (never below the minimum). A one-frame read starts at the random delay every scheduled poll starts at.
  const uint32_t interval =
      data_object && interval_ms != 0 ? std::max(interval_ms, DEVICE_READING_MIN_INTERVAL_MS) : interval_ms;
  this->device_reading_poll_policy_.set_interval(key, interval, millis(), poll_jitter_random());
  if (data_object)
    this->device_reading_poll_policy_.set_first_poll(key, DEVICE_READING_FIRST_READ_DELAY_MS, millis());
}

void IOHomeControlComponent::note_status_reported_(const std::string &device_id) {
  this->status_refresh_policy_.restart_interval(device_id, millis(), poll_jitter_random());
}

void IOHomeControlComponent::schedule_background_poll_backoff_(const std::string &device_id, bool auth_like,
                                                               bool device_moving) {
  uint32_t const now = millis();
  uint8_t const skipped_before = this->poll_policy_.get_moving_poll_misses(device_id);
  uint32_t const backoff_ms = this->poll_policy_.on_exchange_failed(device_id, auth_like, now, device_moving);
  if (backoff_ms > 0 && this->poll_policy_.get_moving_poll_misses(device_id) > skipped_before) {
    ESP_LOGD(TAG, "Status poll miss for moving device %s skipped (%u of %u): next poll in %" PRIu32 " ms",
             device_id.c_str(), this->poll_policy_.get_moving_poll_misses(device_id), MOVING_POLL_MISSES_SKIPPED,
             backoff_ms);
  } else if (backoff_ms > 0) {
    ESP_LOGD(TAG,
             "Background status poll backoff for device %s: delay=%" PRIu32
             " ms auth_like=%s status_failures=%u auth_failures=%u",
             device_id.c_str(), backoff_ms, YESNO(auth_like), this->poll_policy_.get_status_poll_failures(device_id),
             this->poll_policy_.get_auth_poll_failures(device_id));
  }
}

void IOHomeControlComponent::add_device(const std::string &device_id) { this->registry_.add(device_id); }

void IOHomeControlComponent::add_device(const std::string &device_id, const DeviceConfig &cfg) {
  this->registry_.add(device_id, cfg);
  if (cfg.automation_lock_read)
    this->begin_automation_lock_reads_(device_id);
}

IoDevice *IOHomeControlComponent::get_device(const std::string &device_id) { return this->registry_.get(device_id); }

void IOHomeControlComponent::set_device_travel_speed(const std::string &device_id, TravelSpeed speed) {
  this->registry_.set_travel_speed(device_id, speed);
}

// === Main loop ===

void IOHomeControlComponent::update_idle_loop_request_() {
  const bool radio_ready = this->initialized_ && this->radio_ != nullptr;
  if (decisions::wants_continuous_loop(radio_ready, radio_ready && this->radio_->is_failed())) {
    this->idle_loop_.start();
  } else {
    this->idle_loop_.stop();
  }
}

int32_t IOHomeControlComponent::wifi_channel() {
#ifdef USE_WIFI
  wifi::WiFiComponent *wifi_component = wifi::global_wifi_component;
  if (wifi_component == nullptr || !wifi_component->is_connected())
    return 0;
  return wifi_component->get_wifi_channel();
#else
  return 0;
#endif
}

uint32_t IOHomeControlComponent::wifi_centre_hz() { return decisions::wifi_channel_centre_hz(wifi_channel()); }

bool IOHomeControlComponent::log_wifi_coexistence_hint_() {
  const uint32_t centre_hz = wifi_centre_hz();
  if (centre_hz == 0 || this->radio_ == nullptr)
    return false;  // Wi-Fi not connected yet: look again on a later loop
  this->wifi_hint_done_ = true;
  const decisions::WifiCoexistence coexistence = decisions::wifi_coexistence(this->radio_->band(), centre_hz);
  if (coexistence.given_up_count == 0)
    return false;
  char given_up[WIFI_HINT_CHANNELS_BUFFER_SIZE];
  size_t used = 0;
  for (size_t i = 0; i < coexistence.given_up_count; i++) {
    const int written = snprintf(given_up + used, sizeof(given_up) - used, "%s%" PRIu32 " MHz", i == 0 ? "" : " and ",
                                 coexistence.given_up_air_hz[i] / decisions::HZ_PER_MHZ);
    if (written < 0 || static_cast<size_t>(written) >= sizeof(given_up) - used)
      break;
    used += static_cast<size_t>(written);
  }
  if (coexistence.has_clear_channel) {
    ESP_LOGI(detail::TAG,
             "Wi-Fi channel %" PRId32
             " is close to io channel %s; requests use the other io channels. Wi-Fi channel %" PRId32 " or %" PRId32
             " keeps %s in use",
             wifi_channel(), given_up, coexistence.lowest_clear_channel, coexistence.highest_clear_channel, given_up);
  } else {
    ESP_LOGI(detail::TAG, "Wi-Fi channel %" PRId32 " is close to io channel %s; requests use the other io channels",
             wifi_channel(), given_up);
  }
  return true;
}

void IOHomeControlComponent::report_radio_failure_change_() {
  // A driver that latches a failure after setup (a runtime BUSY timeout) short-circuits every later
  // command while the component keeps running. Say so once, when it happens: an error line, ESPHome's
  // warning status (which drives a configured status_led) and every device's Active Issue sensor,
  // rather than only in dump_config().
  if (!this->radio_failure_reported_ && this->radio_->is_failed()) {
    this->radio_failure_reported_ = true;
    const char *const reason = this->radio_->failure_reason();
    // A bridge that an update can bring back names that in its reason; any other failure needs a reboot.
    const char *const hint = this->radio_->firmware_info().updatable ? "" : "; reboot the board";
    ESP_LOGE(TAG, "Radio stopped responding: %s%s", reason != nullptr ? reason : "no recorded cause", hint);
    this->status_set_warning("radio stopped responding");
    // Every device's Active Issue sensor shows it: a dead radio breaks every device.
    for (const auto &entry : this->registry_)
      this->notify_device_update_(entry.first);
  } else if (this->radio_failure_reported_ && !this->radio_->is_failed()) {
    // A bridge that was updated is a radio again.
    this->radio_failure_reported_ = false;
    this->status_clear_warning();
    for (const auto &entry : this->registry_)
      this->notify_device_update_(entry.first);
  }
}

void IOHomeControlComponent::loop() {
  if (!this->initialized_)
    return;
  if (!this->wifi_hint_done_)
    this->log_wifi_coexistence_hint_();
  if (this->radio_state_dirty_) {
    this->radio_state_dirty_ = false;
    this->report_radio_failure_change_();
    this->update_idle_loop_request_();
    for (const auto &callback : this->radio_state_callbacks_)
      callback();
  }
  if (this->radio_test_mode_)
    return;

  // 1W frames an exchange heard and ignored are handled first: they are older than anything the
  // idle receiver can hold, and the burst window they open gates the operation dispatched below.
  if (!this->busy_)
    this->drain_overheard_oneway_frames_();

  // Check for received packets (non-blocking)
  if (!this->busy_) {
    RadioRxPacket packet{};
    if (this->radio_->check_for_packet(packet))
      this->process_received_packet_(packet);
  }

  // A blocking exchange makes the radio deaf for 1–3 s. When a linked remote's press schedules a
  // status poll, dispatching it while that same remote is still transmitting would blind the hub
  // to the rest of the press — so background polls yield for a moment. Control operations never do.
  if (!this->busy_ && !this->defer_background_poll_()) {
    this->process_pending_operation_();
  }

  // Frequency hopping: the protocol dwell is 2.7 ms per channel (HOP_TIME_US). The idle hop is only
  // checked here, once per loop pass, so update_idle_loop_request_() asks ESPHome for a continuous
  // loop while the radio listens (ADR 0086); with the default 16-30 ms pass a short-preamble frame
  // of a one-way remote would be heard only when the pass happens to sit on its channel. A frame
  // or a start preamble on the current channel holds the hop (RadioDriver::reception_in_progress()),
  // so a receiver that lands inside a preamble stays for the frame; the driver renews that hold
  // while the preamble is still on air, so a long wake-up preamble keeps the channel to its sync.
  // An exchange retunes explicitly to a named channel before every TX, so it never depends on the
  // idle channel. A radio that scans the hop channels by itself (RadioDriver::run_idle_scan())
  // takes the idle pass over and the host does not hop.
  //
  // Diagnostics build flag: park the receiver on one channel instead of hopping. A hopping monitor
  // is on any given channel roughly a third of the time, so "the capture never shows frame X" is
  // weak evidence — locking to the channel under study makes an absence mean something. Define it
  // to the channel in Hz, e.g. -DIOHOME_LOCK_CHANNEL_HZ=868950000 for CH2, the command channel.
  // Only useful for a passive monitor: a hub that cannot hop will miss replies on other channels.
#ifdef IOHOME_LOCK_CHANNEL_HZ
  if (!this->busy_ && this->radio_ != nullptr && this->radio_->get_current_freq() != IOHOME_LOCK_CHANNEL_HZ)
    this->radio_->change_frequency(IOHOME_LOCK_CHANNEL_HZ);
#else
  if (!this->busy_) {
    if (this->key_extraction_awaiting_reply_()) {
      this->listen_for_key_extraction_peer_();
    } else if (!this->radio_->run_idle_scan()) {
      this->exchange_engine_.maybe_hop();
    }
  }
#endif

  // A window that ran out ends a settling device's wait for its confirming poll. Radio-free, so
  // not held back by busy_.
  this->settle_ended_status_tracking_();

  // Periodic status polling
  if (!this->busy_) {
    auto due = this->poll_policy_.pop_due_device(millis());
    if (due.has_value())
      this->queue_request_device_status(*due);
    this->queue_due_periodic_polls_();
    this->queue_due_catchup_reads_();
  }
}

// One listen slice of the key-extraction responder's scan. Long enough that the gap between two
// slices (the rest of the loop pass, about one ESPHome loop interval, when the radio stays on one
// channel) is a small part of the time, short enough that other components keep running.
static constexpr uint32_t KEY_EXTRACTION_SCAN_SLICE_MS = 200;

void IOHomeControlComponent::listen_for_key_extraction_peer_() {
  if (this->key_extraction_.in_session_hold()) {
    // The peer answers on the session's channel within the session window, with a short preamble,
    // so the radio waits there. Frequency test first, deliberately: reception_in_progress() is not
    // a free predicate (on SX1276 it can force a set_mode_standby()/set_mode_rx() cycle).
    const uint32_t freq = this->key_extraction_.session_freq();
    if (this->radio_->get_current_freq() != freq && !this->radio_->reception_in_progress())
      this->radio_->change_frequency(freq);
    return;
  }
  // Outside the window the peer's next frame is a new request, which may go out on any channel, so
  // scan all three as a device does between sessions: the same rotating listen as discovery (the
  // chip's own dwell, staying on a channel while a preamble or sync word is coming in). The idle hop
  // is too coarse for this: it moves once per loop pass, so it can sit on one channel for longer
  // than a start preamble lasts.
  // A discovery answer waiting for its slot is sent by the scheduler, which runs only after this
  // pass returns: end the slice by its slot, and skip it once the slot has come.
  uint32_t window_ms = KEY_EXTRACTION_SCAN_SLICE_MS;
  if (this->key_extraction_.discover_reply_pending()) {
    window_ms = std::min(window_ms, this->key_extraction_.ms_until_discover_reply());
    if (window_ms == 0)
      return;
  }
  ListenSpec spec;
  spec.window_ms = window_ms;
  spec.policy = ListenPolicy::ROTATE_ALL_CHANNELS;
  spec.linger_on_preamble = true;
  spec.linger_dwell_ms = PREAMBLE_LINGER_DWELL_MS;
  RadioRxPacket packet{};
  IoFrame frame;
  // Every frame ends the slice and goes through the normal receive path, so the responder, 1W
  // remotes and status reports see it exactly as they would from the idle hop.
  // busy_ covers the listen only: the frame is processed after it, as in the idle receive path.
  const ListenOutcome outcome = this->with_busy_([&] {
    return this->exchange_engine_.listen(
        spec, packet, frame,
        [](const IoFrame * /*parsed*/, const RadioRxPacket & /*pkt*/) { return ReplyDisposition::ACCEPT; });
  });
  if (outcome == ListenOutcome::ACCEPTED)
    this->process_received_packet_(packet);
}

void IOHomeControlComponent::queue_due_catchup_reads_() {
  const uint32_t now = millis();
  // A read the device left unanswered is retried once, one catch-up delay later (ADR 0095).
  for (const std::string &device_id : this->poll_policy_.take_due_catchup_retries(now)) {
    ESP_LOGD(TAG, "Device %s: catch-up read unanswered, reading it once more", device_id.c_str());
    this->queue_request_device_status(device_id);
  }
  if (!this->poll_policy_.take_due_catchup(now))
    return;
  const std::vector<std::string> devices = this->registry_.all_linked_devices();
  ESP_LOGD(TAG, "No exchange for %" PRIu32 " ms after linked-remote activity: reading %zu linked device(s)",
           this->tuning_.remote_activity_catchup_poll_ms, devices.size());
  // One ordinary status read each, no follow-up window: a missed press may have set a device moving,
  // so the read treats its state as unknown and leads with the short attempt a moving receiver hears;
  // an answer that says moving opens the follow-up window by itself (follow_moving_report()).
  for (const std::string &device_id : devices) {
    this->poll_policy_.start_catchup_read(device_id);
    this->queue_request_device_status(device_id);
  }
}

void IOHomeControlComponent::queue_status_refresh_(const std::string &device_id) {
  ESP_LOGD(TAG, "Device %s: no status reported for a refresh interval (%" PRIu32 " s): reading it", device_id.c_str(),
           this->status_refresh_policy_.get_interval(device_id) / 1000);
  this->queue_request_device_status(device_id);
}

void IOHomeControlComponent::begin_automation_lock_reads_(const std::string &device_id) {
  const IoDevice *dev = this->get_device(device_id);
  if (dev == nullptr || !dev->automation_lock_read || this->automation_lock_reads_ended_.contains(device_id) ||
      this->automation_lock_read_policy_.get_interval(device_id) != 0)
    return;
  this->automation_lock_read_policy_.set_interval(device_id, AUTOMATION_LOCK_READ_INTERVAL_MS, millis(),
                                                  poll_jitter_random());
}

void IOHomeControlComponent::follow_automation_lock_schedule_(const std::string &device_id, AutomationLock lock) {
  const IoDevice *dev = this->get_device(device_id);
  if (dev == nullptr || !dev->automation_lock_read || this->automation_lock_reads_ended_.contains(device_id))
    return;
  PeriodicPollPolicy &schedule = this->automation_lock_read_policy_;
  if (lock == AutomationLock::FREE) {
    schedule.stop(device_id);
  } else if (lock == AutomationLock::LOCKED) {
    // The boot read that is still waiting gives way to the hourly one: the lock is known now.
    if (schedule.get_interval(device_id) == 0)
      schedule.set_interval(device_id, AUTOMATION_LOCK_READ_INTERVAL_MS, millis(), poll_jitter_random());
    schedule.restart_interval(device_id, millis(), poll_jitter_random());
  }
}

void IOHomeControlComponent::end_automation_lock_reads_(const std::string &device_id) {
  this->automation_lock_reads_ended_.insert(device_id);
  this->automation_lock_read_policy_.stop(device_id);
}

void IOHomeControlComponent::queue_due_periodic_polls_() {
  /// One periodic poll: its schedule and what to queue for a device that comes due.
  struct DuePoll {
    PeriodicPoll poll;
    void (IOHomeControlComponent::*queue)(const std::string &key);  ///< Takes a device id; DEVICE_READING a key.
  };
  // A device that reported nothing for a whole refresh interval is read. Each status it reports moves
  // its refresh a whole interval out (note_status_reported_()), so a device read often enough never
  // gets here.
  static constexpr DuePoll DUE_POLLS[] = {
      {PeriodicPoll::STATUS_REFRESH, &IOHomeControlComponent::queue_status_refresh_},
      {PeriodicPoll::DEVICE_READING, &IOHomeControlComponent::queue_request_device_reading},
      {PeriodicPoll::AUTOMATION_LOCK_READ, &IOHomeControlComponent::queue_automation_lock_read_},
  };
  for (const DuePoll &entry : DUE_POLLS) {
    PeriodicPollPolicy &schedule = this->periodic_poll_policy_(entry.poll);
    // has_due() first, so a random number is drawn only when pop_due_device() uses it.
    if (!schedule.has_due(millis()))
      continue;
    if (const auto due = schedule.pop_due_device(millis(), poll_jitter_random()); due.has_value())
      (this->*entry.queue)(*due);
  }
}

#ifdef IOHOME_BRIDLE
void IOHomeControlComponent::dump_bridle_config_() {
  ESP_LOGCONFIG(detail::TAG, "  Co-processor link: UART%s, band %s, trace %s",
                this->uart_stream_.has_uart() ? "" : " (missing)", this->bridle_band_.c_str(),
                this->bridle_trace_ ? "on" : "off");
  if (this->bridle_tx_power_dbm_.has_value()) {
    ESP_LOGCONFIG(detail::TAG, "  TX Power: %d dBm requested", *this->bridle_tx_power_dbm_);
  } else {
    ESP_LOGCONFIG(detail::TAG, "  TX Power: the radio's maximum");
  }
}
#endif

void IOHomeControlComponent::dump_config() {
  ESP_LOGCONFIG(detail::TAG, "IO-Homecontrol:");
  ESP_LOGCONFIG(detail::TAG, "  Node ID: %s", this->node_id_str_.c_str());
  ESP_LOGCONFIG(detail::TAG, "  Radio: %s", this->radio_type_.c_str());
#ifdef IOHOME_BRIDLE
  if (this->radio_type_ == "bridle") {
    this->dump_bridle_config_();
  } else {
    ESP_LOGCONFIG(detail::TAG, "  TX Power: %u dBm", this->tx_power_);
  }
#else
  ESP_LOGCONFIG(detail::TAG, "  TX Power: %u dBm", this->tx_power_);
#endif
  // Printed for every board, from the dump rather than from setup(): the durations decide whether a
  // directed start frame is heard at all, and a reporter's pasted log is usually captured after
  // boot, where setup()'s output is already gone. Each is also shown in programmed bytes on this
  // radio, the number the driver actually sends.
  if (this->radio_ != nullptr) {
    ESP_LOGCONFIG(detail::TAG, "  Start preamble: %g ms (%u bytes)",
                  static_cast<double>(this->tuning_.start_preamble_ms), this->exchange_engine_.start_preamble());
    ESP_LOGCONFIG(detail::TAG, "  Wake-up preamble: %g ms (%u bytes)",
                  static_cast<double>(this->tuning_.low_power_wake_ms), this->exchange_engine_.wake_preamble());
    ESP_LOGCONFIG(detail::TAG, "  Response preamble: %g ms (%u bytes)",
                  static_cast<double>(this->tuning_.response_preamble_ms), this->radio_->response_preamble());
  }
  this->warn_if_wake_too_long_for_oneway_();
  ESP_LOGCONFIG(detail::TAG, "  Discovery preamble: %g ms (%s)",
                static_cast<double>(effective_discovery_preamble_ms(this->tuning_)),
                this->tuning_.pairing_discovery_preamble_set
                    ? "set in tuning"
                    : (this->tuning_.pairing_discovery_low_power ? "wake-up preamble, discovery is low-power"
                                                                 : "follows the start preamble"));
  if (!this->radio_failure_reason_.empty())
    ESP_LOGE(detail::TAG, "  Radio setup failed: %s", this->radio_failure_reason_.c_str());
#ifdef IOHOME_UNSAFE_LOG_KEY_MATERIAL
  // The setup() banner in short: a log client that connects after boot only receives this dump, and
  // it is the reader who most needs the instruction to rebuild before sharing logs.
  ESP_LOGE(detail::TAG, "  IOHOME_UNSAFE_LOG_KEY_MATERIAL IS ENABLED -- FRAME LOGS EXPOSE YOUR SYSTEM KEY");
  ESP_LOGE(detail::TAG, "  Not safe to share logs from: rebuild without this flag as soon as you are done capturing.");
#endif
  if (this->tuning_.active) {
    // Same snapshot setup() logs once at boot, for the same reason.
    ESP_LOGCONFIG(detail::TAG, "  %s", tuning_config_full_snapshot(this->tuning_).c_str());
  }
  LOG_PIN("  RST Pin: ", this->rst_pin_);
  if (this->dio0_pin_ != nullptr)
    LOG_PIN("  DIO0 Pin: ", this->dio0_pin_);
  if (this->dio1_pin_ != nullptr)
    LOG_PIN("  DIO1 Pin: ", this->dio1_pin_);
  if (this->dio4_pin_ != nullptr)
    LOG_PIN("  DIO4 Pin: ", this->dio4_pin_);
  if (this->busy_pin_ != nullptr)
    LOG_PIN("  BUSY Pin: ", this->busy_pin_);
  // Stated on every boot/log connect, so a posted log shows whether low-power devices get the
  // per-try preamble order (ADR 0040) without anyone having to share their tuning YAML.
  ESP_LOGCONFIG(detail::TAG, "  Low-power wake belief: %s",
                this->tuning_.low_power_wake_belief ? "on" : "off (tuning: low_power_wake_belief: false)");
  // The window a start frame listens for its reply: the band's, or the user's `exchange_start_response_wait_ms`.
  const IoBand &band = this->radio_ != nullptr ? this->radio_->band() : IO_868_BAND;
  ESP_LOGCONFIG(detail::TAG, "  Start reply window: %u ms (%s)",
                static_cast<unsigned>(decisions::start_reply_window_ms(this->tuning_, band)),
                this->tuning_.exchange_start_response_wait_ms.has_value() ? "tuning: exchange_start_response_wait_ms"
                                                                          : "the radio's band");
  ESP_LOGCONFIG(detail::TAG, "  Devices: %zu", this->registry_.size());
  this->dump_device_power_class_config_();
  this->dump_linked_remotes_config_();

  this->dump_oneway_controllers_config_();

  if (this->radio_ != nullptr) {
    // A driver that latched a failure after setup (a runtime BUSY timeout) short-circuits every
    // later command while the component itself is not marked failed. loop() reports it once when it
    // happens; repeat it here for log clients that connect later.
    if (this->radio_->is_failed()) {
      const char *const reason = this->radio_->failure_reason();
      ESP_LOGE(detail::TAG, "  Radio failed after setup: %s", reason != nullptr ? reason : "no recorded cause");
    }
    this->radio_->dump_front_end();
    this->radio_->dump_debug();
  }

#ifdef IOHOME_LR1121_FIRMWARE_UPDATE
  this->dump_lr1121_firmware_update_debug_();
#endif
}

void IOHomeControlComponent::dump_device_power_class_config_() {
  // Which devices count as low-power and why: a declared `low_power:` stands, otherwise the radio's band decides.
  for (const auto &entry : this->registry_) {
    if (entry.second.registered_by_pairing)
      continue;
    ESP_LOGCONFIG(detail::TAG, "    %s low_power: %s (%s)", entry.first.c_str(), entry.second.low_power ? "yes" : "no",
                  this->registry_.low_power_source(entry.first) == LowPowerSource::DECLARED ? "declared in YAML"
                                                                                            : "band default");
  }
}

void IOHomeControlComponent::dump_linked_remotes_config_() const {
  // A `drives:` link is stored with the remote links under the identity's own address (ADR 0116), but it is
  // not a remote: it is listed under its identity in the 1W Controllers section instead.
  size_t remote_count = 0;
  this->registry_.for_each_linked_remote(
      [this, &remote_count](const std::string &remote_id, const std::vector<std::string> & /*devices*/) {
        if (!this->is_oneway_identity_address_(remote_id))
          ++remote_count;
      });
  if (remote_count > 0) {
    ESP_LOGCONFIG(detail::TAG, "  Linked Remotes: %zu", remote_count);
    this->registry_.for_each_linked_remote(
        [this](const std::string &remote_id, const std::vector<std::string> &devices) {
          if (this->is_oneway_identity_address_(remote_id))
            return;
          for (const auto &device_id : devices)
            ESP_LOGCONFIG(detail::TAG, "    - remote %s -> device %s", remote_id.c_str(), device_id.c_str());
        });
  }
}

bool IOHomeControlComponent::is_oneway_identity_address_(const std::string &node_id) const {
  for (const auto &identity : this->oneway_controllers().all()) {
    if (node_id_to_string(identity.node_id) == node_id)
      return true;
  }
  return false;
}

void IOHomeControlComponent::dump_oneway_driven_devices_(const OneWayControllerIdentity &identity) const {
  const std::vector<std::string> *driven = this->registry_.linked_devices(node_id_to_string(identity.node_id));
  if (driven == nullptr)
    return;
  for (const auto &device_id : *driven)
    ESP_LOGCONFIG(detail::TAG, "      drives device %s", device_id.c_str());
}

void IOHomeControlComponent::dump_oneway_controllers_config_() const {
  if (this->oneway_controllers().empty())
    return;
  ESP_LOGCONFIG(detail::TAG, "  1W Controllers: %zu", this->oneway_controllers().all().size());
  for (const auto &identity : this->oneway_controllers().all()) {
    // A derived address is reproducible from the YAML, but nothing in the YAML shows it — so
    // print it, and mark it derived, or a user debugging a collision has nowhere to look. Keys
    // are never printed here (ADR 0011); only addresses and classes. The resolved ACEI and
    // destination let a user eyeball this against a capture of their real remote (ADR 0031).
    const OneWayWireProfile profile = resolve_oneway_wire_profile(identity.manufacturer);
    // The power class is printed for every identity, including the ones that never set the key, so
    // a reporter's boot log always shows which shape their build actually transmits (ADR 0038).
    ESP_LOGCONFIG(
        detail::TAG, "    - %s: node %s%s, class 0x%02X, acei 0x%02X%s, broadcast %s%s, power %s", identity.id.c_str(),
        node_id_to_string(identity.node_id).c_str(), identity.node_id_derived ? " (derived)" : "",
        static_cast<unsigned>(identity.io_device_type), static_cast<unsigned>(effective_execute_acei(identity)),
        has_execute_acei_override(identity) ? " (override)" : "", identity.execute_broadcast_all ? "all" : "typed",
        profile.profile_is_a_guess ? " [no vendor profile — Somfy-shaped]" : "",
        oneway_power_class_name(identity.power_class));
    if (identity.execute_fp1.has_value()) {
      ESP_LOGCONFIG(detail::TAG, "      execute_fp1=0x%04X (experimental)",
                    static_cast<unsigned>(*identity.execute_fp1));
    }
    // Whether open/close are mirrored on the wire, and who decided: the kind or `invert_position:`.
    ESP_LOGCONFIG(detail::TAG, "      inverted=%s", oneway_inverted_label(identity));
    // The devices this identity drives (`drives:`, ADR 0116): each is read after the identity's own commands.
    this->dump_oneway_driven_devices_(identity);

    // The VELUX enrollment gesture ignores io_device_type and sweeps a fixed class set instead —
    // the most surprising resolved value on the identity, so print it (ADR 0032).
    if (profile.enroll_gesture == EnrollGesture::VELUX_KLI) {
      std::string classes;
      std::array<char, ENROLLMENT_CLASS_HEX_BUFFER_SIZE> byte_hex{};
      for (const DeviceType c : effective_enrollment_classes(identity)) {
        if (c == DeviceType::UNKNOWN)
          continue;
        snprintf(byte_hex.data(), byte_hex.size(), "%02X", static_cast<unsigned>(c));
        classes += classes.empty() ? "0x" : " 0x";
        classes += byte_hex.data();
      }
      ESP_LOGCONFIG(detail::TAG, "        enroll: VELUX KLI gesture, 0x30 sweep -> %s", classes.c_str());
    }
  }
}

}  // namespace home_io_control
}  // namespace esphome
