#pragma once

/// @file platform_entity_base.h
/// @brief Shared device-binding mixins for IO-Homecontrol entity platforms.
/// @ingroup hioc_platforms
///
/// IOHomeCover, IOHomeLight, IOHomeSwitch and IOHomeLock all bind an ESPHome entity to a hub
/// device: the same YAML setters, the same registration ritual in setup() (which delivers only
/// that device's updates to the entity), the same setup gate for a declared kind the entity cannot
/// drive, and the same poll-interval dump_config line. Settings only one platform has stay on that
/// platform and reach the registration through its configuration hook. DeviceBoundEntity centralizes exactly that
/// shared state and wiring. The auto-generated companion diagnostic sensors share a smaller, observe-only binding;
/// DeviceBoundCompanion centralizes that one. A third mixin, HubBoundEntity, holds the single parent pointer that the
/// hub-level control entities (which act on the hub as a whole and have no device to bind to) would otherwise each
/// restate. The mixins hold the ports of hub_ports.h that their entities use, never the hub class itself.
///
/// All three are intentionally NOT ESPHome base classes — they are plain mixins the entities inherit
/// alongside their real ESPHome base (cover::Cover, light::LightOutput, switch_::Switch,
/// lock::Lock, text_sensor::TextSensor, sensor::Sensor). Entity-specific state mapping (cover
/// position/tilt/movement inference, binary on/off decoding, each companion's value rendering)
/// deliberately stays in the entities; only the device-binding plumbing lives here.

#include "hub_ports.h"
#include "proto_device_kinds.h"
#include "status_poll_policy.h"
#include "device_readings.h"
#include "proto_frame.h"

#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace esphome {
namespace home_io_control {

namespace detail {

/// @brief The port of type @p Port that a hub provides, or null when its type does not implement it.
///
/// Lets an entity's `set_parent(hub)` take the ports it uses from whatever the generated code (or a test)
/// passes, without the entity naming the hub class: the real hub implements all three ports, a test double
/// only the ones its test needs.
/// @tparam Port Port interface to take.
/// @tparam Hub Type of the object passed to `set_parent()`.
/// @param hub Object to take the port from.
template<typename Port, typename Hub> [[nodiscard]] Port *port_of(Hub *hub) {
  if constexpr (std::is_convertible_v<Hub *, Port *>) {
    return hub;
  } else {
    return nullptr;
  }
}

/// @return Whether entities of a device show a requested value ahead of the device's answer (YAML
/// `optimistic_state:`, IoDevice::optimistic_state); false while the device is not known to the hub.
[[nodiscard]] inline bool shows_requested_values(HubDevicePort *port, const std::string &device_id) {
  const IoDevice *dev = port != nullptr ? port->get_device(device_id) : nullptr;
  return dev != nullptr && dev->optimistic_state;
}

/// @return Whether two shown values are the same; two NaNs are.
template<typename T> [[nodiscard]] bool same_shown(const T &a, const T &b) {
  if constexpr (std::is_floating_point_v<T>) {
    return (std::isnan(a) && std::isnan(b)) || a == b;
  } else {
    return a == b;
  }
}

}  // namespace detail

/// @brief The entity side of queued heater writes: the entity's own reports, and a count of its requests that are not
/// over yet.
/// @ingroup hioc_platforms
///
/// An entity that queues its writes (HubHeatingPort::queue_heater_write()) holds one of these. queue() marks every
/// request with the follower's own address as its origin (HeaterWriteRequest::origin), every report of a request
/// carries it back, and the follower hands the entity the reports with its origin and no other's. A request is not
/// over until its last report (HeaterWriteReportKind::DONE, or DROPPED when a newer request of the same device
/// replaced it in the queue); the follower counts the requests it queued that are not over, so any number of requests
/// is followed to its end with nothing stored per request. The reports of a step (HeaterWriteReportKind::STEP and
/// STEP_OVER) do not end a request.
///
/// The address is the origin because a request stays plain data that way: nothing is registered with the hub or the
/// queue, nothing is handed out or given back, and the queue and the controller only carry a pointer they never
/// look into. The follower is a member of its entity, which lives as long as the firmware, so the address names one
/// follower for good.
class HeaterWriteFollower {
 public:
  /// @brief Subscribe to the hub's heater write reports.
  /// @param port The heating port; null (a hub that has none) subscribes to nothing.
  /// @param on_report Called, from the main loop, with every report of a request of this entity. By the last report
  ///        of a request, waiting() already counts it as over.
  void follow(HubHeatingPort *port, std::function<void(const HeaterWriteReport &)> on_report) {
    if (port == nullptr)
      return;
    port->add_heater_write_report_callback([this, on_report = std::move(on_report)](const HeaterWriteReport &report) {
      if (report.origin != this)
        return;
      if ((report.kind == HeaterWriteReportKind::DONE || report.kind == HeaterWriteReportKind::DROPPED) &&
          this->open_requests_ != 0)
        --this->open_requests_;
      on_report(report);
    });
  }

  /// @brief Queue a request as this entity's and follow it.
  /// @details The request is counted before the hub is called: a request of this entity that this one replaces in the
  ///          queue is reported as dropped from inside this call, and waiting() holds throughout, so the entity does
  ///          not take that report for the end of its writing.
  /// @param port The heating port.
  /// @param request The write; its origin is set here.
  /// @return The request's ticket, carried by its reports.
  uint32_t queue(HubHeatingPort &port, HeaterWriteRequest request) {
    request.origin = this;
    ++this->open_requests_;
    return port.queue_heater_write(request);
  }

  /// @return true while a request of this entity has not sent its last report.
  [[nodiscard]] bool waiting() const { return this->open_requests_ != 0; }

 private:
  size_t open_requests_{0};  ///< The requests queued by this entity whose last report has not come.
};

/// @brief The value a user asked a heater for in one field, beside the confirmed one, until the device answers
/// (ADR 0179).
/// @ingroup hioc_platforms
///
/// An entity shows value() while it holds one, else what the device confirmed. The life of a request: request() when
/// the command is queued, queued() with the ticket the queue gave, then the reports of that request. A step that was
/// not accepted takes the value back. After the acceptance the first reading of the field ends it: the entity says how
/// often the device answered that reading (reading_answers()), so a reading of another field, or one taken before the
/// acceptance, does not count. A newer request() takes the place of an older one, and the reports of the older ticket
/// then change nothing. The value lives here and nowhere else: not in the device record, not in a plan.
/// @tparam T Type of the field as the entity shows it.
template<typename T> class RequestedValue {
 public:
  /// @brief Take a value a command asks for. Call before the request is queued: a request that the queue reports as
  /// dropped from inside the call is then an older one.
  /// @param value What was asked.
  /// @param step The step of the request that writes it.
  void request(T value, const HeaterWriteStep &step) {
    this->value_ = std::move(value);
    this->step_ = step;
    this->ticket_ = 0;
    this->answers_at_acceptance_.reset();
  }
  /// @brief Name the request that the value taken last belongs to.
  /// @param ticket What queueing the request returned (HeaterWriteFollower::queue()).
  void queued(uint32_t ticket) {
    if (this->value_ && this->ticket_ == 0)
      this->ticket_ = ticket;
  }
  /// @return The requested value, or nullopt while the entity shows the confirmed one.
  [[nodiscard]] const std::optional<T> &value() const { return this->value_; }
  /// @return Whether @p report says how the step of the held value ended: its request's STEP for that field, or its
  /// DROPPED.
  [[nodiscard]] bool concerns(const HeaterWriteReport &report) const {
    if (!this->value_ || report.ticket != this->ticket_)
      return false;
    if (report.kind == HeaterWriteReportKind::DROPPED)
      return true;
    return report.kind == HeaterWriteReportKind::STEP && report.step.same_target(this->step_);
  }
  /// @brief Take a report of a queued write.
  /// @param report The report; one that does not concern the held value changes nothing.
  /// @param answers How often the device has answered the field's reading by now.
  /// @return true when the value was taken back: the step was not accepted, or the request never ran.
  bool take_report(const HeaterWriteReport &report, uint32_t answers) {
    if (!this->concerns(report))
      return false;
    if (report.kind == HeaterWriteReportKind::STEP && report.result == HeaterWriteStepResult::ACCEPTED) {
      this->answers_at_acceptance_ = answers;
      return false;
    }
    this->end();
    return true;
  }
  /// @brief End the value when its field was read since the device accepted it.
  /// @param answers How often the device has answered the field's reading by now.
  /// @return true when the value ended.
  bool take_reading(uint32_t answers) {
    if (!this->answers_at_acceptance_ || *this->answers_at_acceptance_ == answers)
      return false;
    this->end();
    return true;
  }
  /// @brief Show the confirmed value from now on.
  void end() {
    this->value_.reset();
    this->answers_at_acceptance_.reset();
  }

 private:
  std::optional<T> value_;
  HeaterWriteStep step_{};                         ///< The step that writes the value.
  uint32_t ticket_{0};                             ///< Its request; 0 until queued() names it.
  std::optional<uint32_t> answers_at_acceptance_;  ///< Set once the device accepted the step.
};

/// @brief An entity of one value that a queued write changes: a heater setting's switch, number or select, a water
/// heater's boost switch or heating slots (ADR 0179).
/// @ingroup hioc_platforms
///
/// The entity says once how its confirmed value is read from the device record and how a value is published (bind()),
/// then hands over its device updates, its write reports and its requests. With `optimistic_state: false` the
/// confirmed value is published at every update that has one, and no requested value is ever held. Otherwise the
/// requested value is published at once, the confirmed one comes back when the write fails or the reading is taken
/// again, and only a change is published.
/// @tparam T Type of the value as the entity publishes it.
template<typename T> class RequestedSetting {
 public:
  /// @brief How the entity reads and shows its value.
  struct Binding {
    std::function<std::optional<T>(const IoDevice &)> confirmed;  ///< What the device holds, when the entity can
                                                                  ///< show it.
    std::function<uint32_t(const IoDevice &)> answers;            ///< How often that value has been read.
    std::function<void(const T &)> publish;
    /// Show that there is no value. Empty for an entity that cannot: it takes no requested value while nothing is
    /// confirmed, since it could not take it back.
    std::function<void()> publish_no_value;
  };

  /// @param port The device port.
  /// @param device_id The entity's device.
  /// @param binding How the value is read and shown.
  void bind(HubDevicePort *port, std::string device_id, Binding binding) {
    this->port_ = port;
    this->device_id_ = std::move(device_id);
    this->binding_ = std::move(binding);
  }

  /// @brief The device record changed.
  /// @param dev The entity's device.
  void take_update(const IoDevice &dev) {
    const bool ended = this->requested_.take_reading(this->binding_.answers(dev));
    const std::optional<T> confirmed = this->binding_.confirmed(dev);
    if (confirmed)
      this->confirmed_ = confirmed;
    if (!dev.optimistic_state) {
      if (confirmed)
        this->binding_.publish(*confirmed);
      return;
    }
    if (this->requested_.value())
      return;
    if (confirmed) {
      this->show_(*confirmed);
    } else if (ended) {
      this->show_confirmed_();
    }
  }

  /// @brief A report of one of the entity's queued writes.
  void take_report(const HeaterWriteReport &report) {
    if (!this->requested_.value())
      return;
    const IoDevice *dev = this->port_->get_device(this->device_id_);
    // A device that is gone answers nothing; its step is reported as not sent and takes the value back.
    if (this->requested_.take_report(report, dev != nullptr ? this->binding_.answers(*dev) : 0))
      this->show_confirmed_();
  }

  /// @brief Queue a write of the value and show what it asks for.
  /// @param writes The entity's follower.
  /// @param port The heating port.
  /// @param request The write, of one step.
  /// @param value What it asks for, as the entity publishes it.
  void queue(HeaterWriteFollower &writes, HubHeatingPort &port, const HeaterWriteRequest &request, const T &value) {
    const IoDevice *dev = this->port_ != nullptr ? this->port_->get_device(this->device_id_) : nullptr;
    const bool takes = dev != nullptr && dev->optimistic_state && !request.steps.empty() &&
                       (this->binding_.publish_no_value || this->confirmed_ || this->binding_.confirmed(*dev));
    if (takes)
      this->requested_.request(value, request.steps.front());
    const uint32_t ticket = writes.queue(port, request);
    if (takes) {
      this->requested_.queued(ticket);
      this->show_(value);
    }
  }

  /// @return true while a requested value is shown.
  [[nodiscard]] bool requested() const { return this->requested_.value().has_value(); }

 private:
  void show_(const T &value) {
    if (this->shown_ && detail::same_shown(*this->shown_, value))
      return;
    this->shown_ = value;
    this->binding_.publish(value);
  }
  void show_confirmed_() {
    if (this->confirmed_) {
      this->show_(*this->confirmed_);
    } else if (this->binding_.publish_no_value) {
      this->shown_.reset();
      this->binding_.publish_no_value();
    }
  }

  HubDevicePort *port_{nullptr};
  std::string device_id_;
  Binding binding_;
  RequestedValue<T> requested_;
  std::optional<T> confirmed_;  ///< The value read last.
  std::optional<T> shown_;      ///< The value published last; kept only while the option is on.
};

/// @brief Mixin holding the hub-device binding shared by all IO-Homecontrol entity platforms.
/// @ingroup hioc_platforms
class DeviceBoundEntity {
 public:
  /// @brief Wire the entity to the hub (called by the generated code).
  /// @details Takes the device port and the heating port from @p hub, whichever it implements.
  /// @tparam Hub Type of the hub; IOHomeControlComponent, or a test double of the ports.
  /// @param hub Hub to take the ports from.
  template<typename Hub> void set_parent(Hub *hub) {
    this->device_port_ = detail::port_of<HubDevicePort>(hub);
    this->heating_port_ = detail::port_of<HubHeatingPort>(hub);
  }
  /// @brief Set the unique IO-Homecontrol device ID (from YAML).
  /// @param id Hexadecimal node ID string (e.g., "123ABC").
  void set_device_id(const std::string &id) { this->device_id_ = id; }
  /// @brief Set the declared device type (from YAML).
  /// @param type Device type enum.
  void set_device_type(DeviceType type) { this->device_type_ = type; }
  /// @brief Set the declared device subtype (from YAML).
  /// @param subtype Subtype value.
  void set_subtype(uint8_t subtype) { this->subtype_ = subtype; }
  /// @brief Set the declared product model below the subtype (YAML `io_model:`).
  /// @param model Model; the codegen only emits a model the declared (type, subtype) offers.
  void set_device_model(DeviceModel model) { this->model_ = model; }
  /// @brief Mark this device as a low-power / duty-cycled receiver. Directed frames to it then set
  /// CTRL1_LOW_POWER and use the long wake-up preamble; an always-alive device (the default) gets
  /// neither. Radio property of the device, shared by all four platforms.
  /// @param low_power True for a battery/solar or otherwise sleeping receiver. Not called when the YAML
  ///        declares none: the device then takes the band's default (DeviceConfig::low_power).
  void set_low_power(bool low_power) { this->low_power_ = low_power; }
  /// @brief Give this device a system key of its own (`system_key:` in YAML).
  /// @details Every exchange with the device then uses this key instead of the hub's. The key is
  /// validated as 32 hex characters at config time, so a parse failure here leaves the device on the
  /// hub key.
  /// @param key 32 hex characters.
  void set_system_key(const std::string &key) {
    this->has_system_key_ = hex_to_bytes(key, this->system_key_, AES_KEY_SIZE);
  }
  /// @brief Configure bounded follow-up polling while a state change is expected.
  /// @param poll_interval_ms Poll interval in milliseconds; zero keeps the default single settle poll only.
  void set_status_poll_interval(uint32_t poll_interval_ms) { this->status_poll_interval_ms_ = poll_interval_ms; }
  /// @brief Show a requested value ahead of the device's answer (YAML `optimistic_state:`, default true). It holds
  /// for every entity of the device: the hub keeps it with the device record (IoDevice::optimistic_state).
  /// @param optimistic_state False to show only what the device confirmed.
  void set_optimistic_state(bool optimistic_state) { this->optimistic_state_ = optimistic_state; }
  /// @brief Ask for one reading to be read on a schedule (generated code, once per reading the YAML declares).
  /// @param reading A reading with a scheduled source: a data object, an event or a limitation; and its zone.
  /// @param interval_ms The interval the reading is read at unless the entity overrides it.
  void add_scheduled_reading(ReadingRef reading, uint32_t interval_ms) {
    this->scheduled_readings_.push_back({reading, interval_ms});
  }
  /// @brief Declare an opt-in entity (`air_temperature:`, `occupancy:`, `energy:`, ...): the heater's polls then read
  /// the registers of its reading, on a kind with the reading's capability only. Applied to the device by
  /// enable_asked_readings_() in setup().
  /// @param reading The reading the entity shows.
  void add_device_reading(DeviceReading reading) { this->asked_readings_.push_back(reading); }

 protected:
  /// One reading the YAML asked for and the interval it is read at unless the entity says otherwise.
  struct ScheduledReading {
    ReadingRef reading;
    uint32_t interval_ms;
  };

  /// @brief Ask the hub to read every reading added by add_scheduled_reading() on its schedule.
  /// @details Call after register_device_binding_(): the hub only schedules a reading of a registered device.
  /// @param override_interval_ms When not zero, the interval of every reading in place of its own (a `sensor:` entry's
  ///        `update_interval:`).
  void schedule_readings_(uint32_t override_interval_ms = 0) const {
    for (const ScheduledReading &scheduled : this->scheduled_readings_) {
      this->device_port_->set_device_reading_poll_interval(this->device_id_, scheduled.reading,
                                                           interval_of(scheduled, override_interval_ms));
    }
  }

  /// @brief Tell the hub which readings the YAML's opt-in entities show, so its polls read them
  /// (HubHeatingPort::enable_device_reading()).
  /// @details Call after register_device_binding_(): the hub only marks a reading of a registered device.
  void enable_asked_readings_() const {
    if (this->heating_port_ == nullptr)
      return;
    for (const DeviceReading reading : this->asked_readings_)
      this->heating_port_->enable_device_reading(this->device_id_, reading);
  }

  /// @brief Emit one dump_config() line per scheduled reading: its name and interval.
  /// @param tag Log tag of the calling entity.
  /// @param override_interval_ms As for schedule_readings_().
  void log_scheduled_readings_(const char *tag, uint32_t override_interval_ms = 0) const {
    for (const ScheduledReading &scheduled : this->scheduled_readings_) {
      const DeviceReadingRow *row = find_device_reading(scheduled.reading.reading);
      ESP_LOGCONFIG(tag, "  Reading: %s every %" PRIu32 " s",
                    row != nullptr ? reading_label(*row, scheduled.reading.zone).c_str() : "unknown",
                    interval_of(scheduled, override_interval_ms) / 1000);
    }
  }

  /// @return The interval a scheduled reading is read at: the override when it is not zero, else the reading's own.
  [[nodiscard]] static uint32_t interval_of(const ScheduledReading &scheduled, uint32_t override_interval_ms) {
    return override_interval_ms != 0 ? override_interval_ms : scheduled.interval_ms;
  }

  /// @brief Perform the shared setup() registration ritual.
  ///
  /// Registers the device with the controller, sets its status-poll interval, subscribes the
  /// entity's update callback, and schedules the delayed initial status request — in the exact
  /// order every entity used before.
  /// @param self The entity itself; used for set_timeout(), since DeviceBoundEntity is not a Component.
  /// @param entity_class Capability class of the registering entity; decides the features of a device
  ///        whose kind the type table does not know.
  /// @param on_update The entity's device-update handler; called only for this entity's device.
  /// @param configure Optional hook that fills the declaration with the entity's own settings (a cover's
  ///        inversion and travel speed, a light's `dimmable`) after the shared fields are set.
  void register_device_binding_(Component *self, DeviceCapabilityClass entity_class,
                                std::function<void(const IoDevice &)> on_update,
                                const std::function<void(DeviceConfig &)> &configure = {}) {
    DeviceConfig config;
    config.type = this->device_type_;
    config.subtype = this->subtype_;
    config.model = this->model_;
    config.entity_class = entity_class;
    config.low_power = this->low_power_;
    config.optimistic_state = this->optimistic_state_;
    config.has_system_key = this->has_system_key_;
    if (this->has_system_key_)
      memcpy(config.system_key, this->system_key_, AES_KEY_SIZE);
    if (configure)
      configure(config);
    this->device_port_->add_device(this->device_id_, config);
    this->device_port_->set_device_status_poll_interval(this->device_id_, this->status_poll_interval_ms_);
    this->device_port_->register_device_callback(
        [this, on_update = std::move(on_update)](const std::string &id, const IoDevice &dev) {
          if (id == this->device_id_)
            on_update(dev);
        });
    // Schedule the delayed initial poll through the public scheduler: Component::set_timeout is
    // protected, and DeviceBoundEntity is a mixin, not a Component subclass, so it cannot call it
    // through `self`. App.scheduler.set_timeout is the public entry point set_timeout wraps.
    App.scheduler.set_timeout(self, "init_status", INITIAL_STATUS_REQUEST_DELAY_MS,
                              [this]() { this->device_port_->queue_request_device_status(this->device_id_); });
  }

  /// @brief What this entity's device can do: the registered device's features, or, before it is
  /// registered, the features its declared kind resolves to.
  /// @param entity_class Capability class of the asking entity.
  [[nodiscard]] DeviceFeatures device_features_(DeviceCapabilityClass entity_class) const {
    if (this->device_port_ != nullptr) {
      if (const IoDevice *dev = this->device_port_->get_device(this->device_id_))
        return dev->features;
    }
    IoDevice declared{};
    declared.type = this->device_type_;
    declared.subtype = this->subtype_;
    declared.model = this->model_;
    declared.entity_class = entity_class;
    resolve_device_features(declared);
    return declared.features;
  }

  /// @brief Setup gate shared by the entities that drive one family of devices: logs why a declared
  /// device kind can not be driven by this entity.
  ///
  /// A device declared with no type passes: discovery may still resolve it, as on the other platforms.
  /// The caller marks the entity failed when this returns true (Component::mark_failed() is not
  /// reachable from a mixin) and returns before registering the binding, so a misconfigured entity never
  /// injects a device into the hub registry.
  /// @param tag Log tag of the calling entity.
  /// @param drivable Whether the declared kind is one the entity can drive; ignored when no type is declared.
  /// @param hint Clause completing "Device X is declared as Y, <hint> — disabling it".
  /// @return True when a declared kind is not drivable and the line was logged.
  [[nodiscard]] bool reject_undrivable_kind_(const char *tag, bool drivable, const char *hint) const {
    if (this->device_type_ == DeviceType::UNKNOWN || drivable)
      return false;
    ESP_LOGE(tag, "Device %s is declared as %s, %s — disabling it", this->device_id_.c_str(),
             format_device_kind(this->device_type_, this->subtype_).c_str(), hint);
    return true;
  }

  /// @brief Emit the shared poll-interval line for dump_config().
  /// @details A device kind that is sent no status read (DeviceFeature::NO_STATUS_READ) gets a line saying so,
  ///          since its `status_poll_interval` has no effect.
  /// @param tag Log tag of the calling entity.
  /// @param resolve_interval For an entity with a fixed cadence of its own, the rule that turns the YAML
  ///        interval (zero when unset) into the interval it polls at, e.g. heater_poll_interval_ms(); null
  ///        (the default) prints the YAML interval as set.
  void log_poll_interval_config_(const char *tag, uint32_t (*resolve_interval)(uint32_t) = nullptr) const {
    if (has_feature(this->device_features_(DeviceCapabilityClass::UNKNOWN), device_feature::NO_STATUS_READ)) {
      ESP_LOGCONFIG(tag, "  Status Poll Interval: none (the device is sent no status read)");
      return;
    }
    const uint32_t interval_ms =
        resolve_interval != nullptr ? resolve_interval(this->status_poll_interval_ms_) : this->status_poll_interval_ms_;
    if (interval_ms == 0) {
      ESP_LOGCONFIG(tag, "  Status Poll Interval: device-hinted settle polling (no fixed interval)");
    } else {
      ESP_LOGCONFIG(tag, "  Status Poll Interval: %" PRIu32 " ms", interval_ms);
    }
  }

  HubDevicePort *device_port_{nullptr};
  HubHeatingPort *heating_port_{nullptr};  ///< Null unless the hub passed to set_parent() implements it.
  std::string device_id_;
  DeviceType device_type_{DeviceType::UNKNOWN};
  uint8_t subtype_{0};
  DeviceModel model_{DeviceModel::NONE};
  uint32_t status_poll_interval_ms_{0};
  bool optimistic_state_{true};
  std::vector<ScheduledReading> scheduled_readings_;  ///< The readings the YAML declared to be read on a schedule.
  std::vector<DeviceReading> asked_readings_;         ///< The readings of the opt-in entities the YAML declared.
  std::optional<bool> low_power_;  ///< Set only when the YAML declares `low_power:`; empty takes the band's default.
  bool has_system_key_{false};
  uint8_t system_key_[AES_KEY_SIZE]{};  ///< Key material: never logged.
};

/// @brief Mixin holding the parent + device-id binding shared by per-device entities that are
/// not full entity platforms: the auto-generated companion diagnostic sensors (device name,
/// active issue, RSSI, last contact, exchange failures, last commanded by, last command source)
/// and the per-device auxiliary control entities (cover favorite/vent buttons, cover silent
/// switch).
/// @ingroup hioc_platforms
///
/// These differ from the main entity platforms (DeviceBoundEntity above) in that they do not own
/// the device: they never call add_device() or configure polling. The companion sensors use
/// register_companion_binding_() to subscribe to update notifications and republish their one
/// value; the auxiliary control entities take only the parent + device-id pair and act on their
/// already-registered device on demand, so register_companion_binding_() stays opt-in. Each class
/// keeps its own value rendering / action logic (including whether a given device state is
/// publishable at all).
class DeviceBoundCompanion {
 public:
  /// @brief Wire the entity to the hub (called by the generated code).
  /// @details Takes the device port and the heating port from @p hub, whichever it implements.
  /// @tparam Hub Type of the hub; IOHomeControlComponent, or a test double of the ports.
  /// @param hub Hub to take the ports from.
  template<typename Hub> void set_parent(Hub *hub) {
    this->device_port_ = detail::port_of<HubDevicePort>(hub);
    this->heating_port_ = detail::port_of<HubHeatingPort>(hub);
  }
  /// @brief Set the device ID whose state this companion sensor exposes.
  /// @param id Hexadecimal node ID string (for example "123ABC").
  void set_device_id(const std::string &id) { this->device_id_ = id; }

 protected:
  /// @brief Shared setup() body: subscribe to this device's updates and publish the initial state.
  ///
  /// No-op when no parent is wired (codegen always wires one before setup() runs).
  /// @param publish Renders and publishes the sensor's value from a device record — or skips
  /// publishing when the record has no meaningful value yet. Runs once immediately when the
  /// device is already registered, then again on every update notification for this device.
  void register_companion_binding_(const std::function<void(const IoDevice &)> &publish) {
    if (this->device_port_ == nullptr)
      return;

    this->device_port_->register_device_callback([this, publish](const std::string &id, const IoDevice &dev) {
      if (id == this->device_id_)
        publish(dev);
    });

    if (const auto *dev = this->device_port_->get_device(this->device_id_); dev != nullptr)
      publish(*dev);
  }

  HubDevicePort *device_port_{nullptr};
  HubHeatingPort *heating_port_{nullptr};  ///< Null unless the hub passed to set_parent() implements it.
  std::string device_id_;
};

/// @brief Mixin for entities bound to the hub itself rather than to one device.
/// @ingroup hioc_platforms
///
/// The hub-level control entities (discover button, scan-paired-devices button, arming switches,
/// firmware-update button, 1W command/enroll buttons, pairing-result and 1W-last-command text
/// sensors) need only the control
/// port — they act on the hub as a whole and have no device to bind to. This holds that one
/// setter and one member so each entity does not restate it. The tuning number/select entities
/// are deliberately not migrated: they take the parent by constructor injection and keep
/// hub_core.h out of their header via a forward declaration.
///
/// Why every one of these is created from the `home_io_control:` block (or a dedicated `button:`
/// entry) and never from a device-bound `switch:`/`button:` platform entry: a user-declared
/// device-bound entry would have to dispatch on the presence of a key (`io_device_id`,
/// `commands:`, `enrollment:`, …) to decide what the entity *is*, so an entry that merely omitted
/// `io_device_id` by mistake could be misread as one of these security-sensitive hub entities
/// instead of failing validation. Creating them from the hub block removes that failure mode:
/// there is no shared schema for a device-bound entity and a hub entity to be confused under.
/// This is the shared reason behind all of them; each entity's own doc adds only what is
/// specific to it (the ADR 0021 permission-vs-arming argument, the ADR 0026 physical-interlock
/// argument, the "2W extraction and 1W adoption are deliberately independent" note, and so on).
class HubBoundEntity {
 public:
  /// @brief Wire the entity to the hub (called by the generated code).
  /// @details Takes the control port from @p hub when it implements it.
  /// @tparam Hub Type of the hub; IOHomeControlComponent, or a test double of the control port.
  /// @param hub Hub to take the port from.
  template<typename Hub> void set_parent(Hub *hub) { this->control_port_ = detail::port_of<HubControlPort>(hub); }

 protected:
  HubControlPort *control_port_{nullptr};
};

/// @brief Mixin for the hub-level entities that additionally scope themselves to one
/// `oneway_controllers:` identity: the 1W command buttons, the 1W enrollment button, and the
/// per-identity "Last 1W Command" text sensor.
/// @ingroup hioc_platforms
///
/// They act on the hub, not on a paired device, so they are HubBoundEntity plus this one handle.
/// The identity is a `oneway_controllers:` block entry, not an address in the hub's device table.
class OneWayControllerBound : public HubBoundEntity {
 public:
  /// @brief Set the controller identity this entity acts as / reports on.
  /// @param id Handle from the `oneway_controllers:` block.
  void set_controller_id(const std::string &id) { this->controller_id_ = id; }

 protected:
  std::string controller_id_;
};

}  // namespace home_io_control
}  // namespace esphome
