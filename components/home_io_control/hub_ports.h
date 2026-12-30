#pragma once

/// @file hub_ports.h
/// @brief The three interfaces through which the entity platforms reach the hub (ADR 0084).
/// @ingroup hioc_hub
///
/// An entity holds a pointer to the port of its kind, never to the hub class: HubDevicePort for the
/// device-bound entities and their companions, HubHeatingPort for the climate and water heater entities
/// and their controls, HubControlPort for the entities that act on the hub as a whole. The hub
/// (IOHomeControlComponent) implements all three, so the generated `set_parent(hub)` call converts to
/// whichever port an entity takes; tests implement a port with a small double instead of building a hub.
///
/// The ports are contracts: they say what an entity may ask of the hub and what it can rely on, not how
/// the hub does it. A hub method an entity needs is a port method; anything else on the hub is out of the
/// entities' reach. The headers included here are the types the method signatures name; this header
/// never includes a hub header.

#include "device_registry.h"
#include "esphome/core/hal.h"
#include "heater_write_request.h"
#include "hub_events.h"
#include "oneway_controller.h"
#include "oneway_transmitter.h"
#include "proto_device_kinds.h"
#include "device_readings.h"
#include "device_dhw.h"
#include "device_heating.h"
#include "device_heating_profiles.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace esphome {
namespace home_io_control {

/// @brief Invoked for one press of a remote the hub heard: the frame decoded as a receiver reads it, with wire
/// values (an inverted kind's mirrored position included).
using OneWayPressFn = std::function<void(const OneWayFrameInfo &press)>;

/// @brief What a device-bound entity or companion needs from the hub: register its device, read the
/// device record, follow its updates, queue radio work for it and set its poll intervals.
/// @ingroup hioc_hub
///
/// All radio work an entity asks for is queued: a `queue_*` call returns at once and the hub performs it
/// from its main loop, so an entity never blocks on the radio. The device is addressed by its
/// hexadecimal node ID string. Calls for an ID the hub does not know are ignored, except where a method
/// says otherwise.
class HubDevicePort {
 public:
  // === Registry ===

  /// @brief Declare a device to the hub, with the metadata from the entity's YAML.
  /// @param device_id Hexadecimal node ID string.
  /// @param cfg Declared type, subtype, model, capability class and per-device overrides.
  virtual void add_device(const std::string &device_id, const DeviceConfig &cfg) = 0;

  /// @brief Declare a device by its ID only, with an undeclared kind that discovery may still resolve.
  /// @param device_id Hexadecimal node ID string.
  virtual void add_device(const std::string &device_id) = 0;

  /// @brief Read a device's record.
  /// @param device_id Hexadecimal node ID string.
  /// @return The record, or nullptr when the device is not declared. The pointer is valid until the
  ///         next declaration of a device.
  [[nodiscard]] virtual IoDevice *get_device(const std::string &device_id) = 0;

  /// @brief Subscribe to every device update. The callback receives the ID of the updated device and
  /// its record, so a subscriber filters for its own device.
  /// @param cb Called after each update, from the main loop.
  virtual void register_device_callback(DeviceUpdateCallback cb) = 0;

  /// @brief Hub-wide radio health: true once the hub has seen its radio stop responding after startup.
  /// Sticky until a reboot, or until the driver takes its failure back (a radio whose firmware update made it usable).
  [[nodiscard]] virtual bool radio_stopped_responding() const = 0;

  /// @brief Render a device's "last commanded by" text, naming this hub when it was the commander.
  /// @param dev Device record to read.
  [[nodiscard]] virtual std::string describe_last_commander(const IoDevice &dev) const = 0;

  // === Per-device settings ===

  /// @brief Select how fast a device's position moves run.
  /// @param device_id Hexadecimal node ID string.
  /// @param speed Speed profile.
  virtual void set_device_travel_speed(const std::string &device_id, TravelSpeed speed) = 0;

  /// @brief Set the interval of the follow-up polls while a state change is expected.
  /// @param device_id Hexadecimal node ID string.
  /// @param poll_interval_ms Interval in milliseconds; zero keeps the single settle poll only.
  virtual void set_device_status_poll_interval(const std::string &device_id, uint32_t poll_interval_ms) = 0;

  /// @brief Opt a device into the status refresh at rest: a status read whenever the device has reported
  /// nothing for a whole interval.
  /// @param device_id Hexadecimal node ID string.
  /// @param interval_ms Interval in milliseconds; zero removes the device from the schedule.
  virtual void set_device_status_refresh_interval(const std::string &device_id, uint32_t interval_ms) = 0;

  /// @brief Opt a device into the scheduled read of one reading: a slice of a data object, the answer to an event
  /// subscription or to a limitation read.
  /// @details A data-object reading is first read about a minute after the call, then every interval; the other kinds
  ///          start at a random delay of 15 to 45 seconds. Takes effect on a reading with a scheduled
  ///          source whose capability the device has (when the row names one); sends nothing itself.
  /// @param device_id Hexadecimal node ID string.
  /// @param reading The reading to read and its zone.
  /// @param interval_ms Interval in milliseconds; a data-object reading is raised to the shortest the hub reads at.
  ///        Zero removes the reading from the schedule.
  virtual void set_device_reading_poll_interval(const std::string &device_id, ReadingRef reading,
                                                uint32_t interval_ms) = 0;

  // === Optimistic state ===

  /// @brief Show a target position before the device confirms it, and notify subscribers. Does nothing
  /// for an unknown device or one that is not optimistic.
  /// @param device_id Hexadecimal node ID string.
  /// @param target_io_position Target in IO units (0 = open, 100 = closed).
  /// @return True when the prediction was applied.
  virtual bool apply_optimistic_target(const std::string &device_id, float target_io_position) = 0;

  /// @brief Show a stop before the device confirms it, and notify subscribers. If the stop then fails, the
  /// prediction it replaced comes back.
  /// @param device_id Hexadecimal node ID string.
  /// @return True when the prediction was applied.
  virtual bool apply_optimistic_stop(const std::string &device_id) = 0;

  /// @brief Show a slat angle before the device confirms it, and notify subscribers. Does nothing for an
  /// unknown device, a non-optimistic one or one that cannot tilt.
  /// @param device_id Hexadecimal node ID string.
  /// @param tilt_percent Slat angle in percent (0-100).
  /// @return True when the prediction was applied.
  virtual bool apply_optimistic_tilt(const std::string &device_id, float tilt_percent) = 0;

  // === Queued radio work ===

  /// @brief Queue a status read.
  /// @param device_id Hexadecimal node ID string.
  virtual void queue_request_device_status(const std::string &device_id) = 0;

  /// @brief Queue the read of the device's name after boot. Not every device is asked: the hub drops the request for
  /// one it sends no status read and would have to wake first.
  /// @param device_id Hexadecimal node ID string.
  virtual void queue_request_device_name(const std::string &device_id) = 0;

  /// @brief Queue a named command (stop, favorite, vent, ...).
  /// @param device_id Hexadecimal node ID string.
  /// @param cmd Command to send.
  /// @return The operation's ticket (never 0), carried by its CoverOperationReport, when the command was queued: the
  ///         hub is running, the device is declared and the command fits its capability class; 0 otherwise. An
  ///         entity ignores the ticket.
  virtual uint32_t queue_device_command(const std::string &device_id, CoverCommand cmd) = 0;

  /// @brief Queue a position move. A tilt move queued for the same device is merged into one exchange.
  /// @param device_id Hexadecimal node ID string.
  /// @param position Target position (0-100).
  virtual void queue_set_device_position(const std::string &device_id, uint8_t position) = 0;

  /// @brief Queue a tilt move. A position move queued for the same device is merged into one exchange.
  /// @param device_id Hexadecimal node ID string.
  /// @param tilt_percent Target tilt (0-100).
  virtual void queue_set_device_tilt(const std::string &device_id, uint8_t tilt_percent) = 0;

  /// @brief Queue a combined position and tilt move.
  /// @param device_id Hexadecimal node ID string.
  /// @param position Target position (0-100).
  /// @param tilt_percent Target tilt (0-100).
  virtual void queue_set_device_position_and_tilt(const std::string &device_id, uint8_t position,
                                                  uint8_t tilt_percent) = 0;

  /// @brief Queue a light level.
  /// @param device_id Hexadecimal node ID string.
  /// @param position Level in IO units (0-100).
  virtual void queue_set_light_position(const std::string &device_id, uint8_t position) = 0;

  /// @brief Queue a light on or off.
  /// @param device_id Hexadecimal node ID string.
  /// @param on Desired state.
  virtual void queue_set_light_state(const std::string &device_id, bool on) = 0;

  /// @brief Queue a fan speed.
  /// @param device_id Hexadecimal node ID string.
  /// @param position Speed in IO units (0-100).
  virtual void queue_set_fan_position(const std::string &device_id, uint8_t position) = 0;

  /// @brief Queue a switch on or off.
  /// @param device_id Hexadecimal node ID string.
  /// @param on Desired state.
  virtual void queue_set_switch_state(const std::string &device_id, bool on) = 0;

  /// @brief Queue a lock or unlock.
  /// @param device_id Hexadecimal node ID string.
  /// @param locked Desired state.
  virtual void queue_set_lock_state(const std::string &device_id, bool locked) = 0;

 protected:
  HubDevicePort() = default;
  HubDevicePort(const HubDevicePort &) = default;
  HubDevicePort &operator=(const HubDevicePort &) = default;
  ~HubDevicePort() = default;  ///< Protected and non-virtual: nothing deletes a hub through its port.
};

/// @brief What the climate and water heater entities and their controls need from the hub: ask for a heater's
/// registers or a water heater's values to be written, follow the write, and read or record the facts of a card.
/// @ingroup hioc_hub
///
/// No method runs radio work (ADR 0143). A heater write is queued like any other device command: queue_heater_write()
/// returns at once and the hub runs the request when the radio is free, reporting each step and the end with the ticket
/// it returned and the request's origin (add_heater_write_report_callback()), so an entity never blocks on the radio
/// and cannot open an exchange of its own. A climate entity queues what the user asked for and the hub's heater
/// controller reads what the heater runs, plans and writes. The water heater's card facts (water_heater_target_range(),
/// water_heater_target_step(), water_heater_mode_name()), set_device_temperature_range(),
/// set_run_length(), enable_device_reading(), enable_clock_sync(), enable_clock_difference() and
/// enable_heating_slots() and enable_model_name() only read or record a setting and send nothing.
class HubHeatingPort {
 public:
  // === Queued writes ===

  /// @brief Queue a write of a heater's registers or a water heater's values, run in order when the radio is free.
  /// @details The write is a control operation: it runs ahead of waiting polls and the heater's waiting poll is kept.
  ///          A newer request that writes every register, reading and climate field the device's last waiting request
  ///          writes replaces it, and the replaced request is reported as dropped; any other request queues behind the
  ///          waiting ones, so the writes of one device keep the order they were given in. A write to a unit whose
  ///          commands wait stays queued while its data transport is busy, and once a step of it has run no newer
  ///          request replaces it (ADR 0178). A request for a device
  ///          the hub does not know, or while the hub is not set up, still runs and reports its steps as not sent.
  /// @param request The device, the steps and who queues it, see HeaterWriteRequest.
  /// @return The request's ticket, never 0, carried by every HeaterWriteReport of it.
  virtual uint32_t queue_heater_write(const HeaterWriteRequest &request) = 0;

  /// @brief Subscribe to the reports of queued heater writes.
  /// @param callback Called for every report of every request, from the main loop; a subscriber keeps the reports of
  ///        the requests it queued (HeaterWriteReport::origin).
  virtual void add_heater_write_report_callback(HeaterWriteReportFn callback) = 0;

  /// @brief Set the temperature range a heater's temperatures are encoded in.
  /// @param device_id Hexadecimal node ID string.
  /// @param min_c Lower end in degrees Celsius.
  /// @param max_c Upper end in degrees Celsius.
  virtual void set_device_temperature_range(const std::string &device_id, float min_c, float max_c) = 0;

  /// @brief Hand the hub the length the user set for a timed run (a towel dryer's boost or drying duration, a boiler's
  /// override duration).
  /// @details The hub keeps it in RAM (IoDevice::run_lengths) and writes it to the run's time-left register right
  ///          after a climate request starts the run, or to the run's length entry right before a row's write starts it
  ///          (ADR 0153, ADR 0173). The entity that shows the length keeps it across reboots and hands it back here at
  ///          every boot. Sends nothing itself; ignored for a device that has no preset or row naming the reading.
  /// @param device_id Hexadecimal node ID string.
  /// @param reading The run-length reading (HeatingPresetEntry::run_length or ValueWrite::run_length), for example
  ///        DeviceReading::BOOST_DURATION.
  /// @param length The length, in the unit of the reading.
  virtual void set_run_length(const std::string &device_id, ReadingRef reading, float length) = 0;

  /// @brief Have every poll of a heater read the registers of one more reading (an entity the YAML declared for it).
  /// @details Takes effect on a reading whose capability the device has; the read of a register stops for good when
  ///          the heater answers it without a value. Sends nothing itself.
  /// @param device_id Hexadecimal node ID string.
  /// @param reading The reading; its registers (reading_polled_registers()) are read at every poll.
  virtual void enable_device_reading(const std::string &device_id, DeviceReading reading) = 0;

  /// @brief Ask the hub to keep a heater's clock in step with its time source (the climate entry's `sync_clock: true`).
  /// @details Takes effect on a device whose capabilities include device_feature::HEATER_CLOCK; the hub then reads the
  ///          clock at its polls and sets it when it is off (ADR 0144). Sends nothing itself.
  /// @param device_id Hexadecimal node ID string.
  virtual void enable_clock_sync(const std::string &device_id) = 0;

  /// @brief Ask the hub to show how far a heater's clock is from its time source (a water heater's
  /// `clock_difference:`).
  /// @details Takes effect on a device whose capabilities include a readable clock (device_feature::HEATER_CLOCK or
  ///          device_feature::HOT_WATER_READABLE_CLOCK); the hub then reads the clock at its polls, once an hour, and
  ///          keeps the difference on the device record (IoDevice::clock_difference_s, ADR 0164). Sends nothing itself,
  ///          and never writes the clock.
  /// @param device_id Hexadecimal node ID string.
  virtual void enable_clock_difference(const std::string &device_id) = 0;

  /// @brief Ask the hub to read a water heater's two heating slots (the water heater's `heating_slots:` text).
  /// @details Takes effect on a device whose capabilities include device_feature::HOT_WATER_HEATING_PROGRAM; the hub
  ///          then reads register 0x000B at its polls and keeps the slots on the device record
  ///          (IoDevice::heating_slots, ADR 0168). A heater that answers it empty is logged once and not asked again.
  ///          Sends nothing itself. A write of the slots is a queued request (queue_heater_write()) with a
  ///          HeatingSlots step.
  /// @param device_id Hexadecimal node ID string.
  virtual void enable_heating_slots(const std::string &device_id) = 0;

  /// @brief Ask the hub to read the name an electric water heater reports once (a `model_name:` text sensor). Sends
  ///        nothing itself.
  /// @param device_id Hexadecimal node ID string.
  virtual void enable_model_name(const std::string &device_id) = 0;

  // === A water heater's card ===

  /// @brief The range a water heater's target is encoded over, which its card offers.
  /// @details The range of the heater's target row (ADR 0110), a fact of its model.
  /// @param device_id Hexadecimal node ID string.
  /// @return The range; NaN at both ends for an unknown device.
  [[nodiscard]] virtual HeatingCardRange water_heater_target_range(const std::string &device_id) const = 0;

  /// @brief The step a water heater's card offers its target in, for a heater that takes only steps.
  /// @details The step of the heater's target row (ADR 0110): the row's own step, or the distance of the knots of the
  ///          register the target is written to when they are evenly spaced.
  /// @param device_id Hexadecimal node ID string.
  /// @return The step in degrees; nullopt for a target that takes any value and for an unknown device.
  [[nodiscard]] virtual std::optional<float> water_heater_target_step(const std::string &device_id) const = 0;

  /// @brief The name a water heater's mode row gives a mode, which says whether the heater has it.
  /// @details The value name of the heater's row of DeviceReading::HOT_WATER_MODE (ADR 0110): the card offers the
  ///          modes it names and maps each to an ESPHome mode by its name.
  /// @param device_id Hexadecimal node ID string.
  /// @param mode The mode.
  /// @return The name; nullptr for a mode the heater lacks and for an unknown device.
  [[nodiscard]] virtual const char *water_heater_mode_name(const std::string &device_id, DhwMode mode) const = 0;

 protected:
  HubHeatingPort() = default;
  HubHeatingPort(const HubHeatingPort &) = default;
  HubHeatingPort &operator=(const HubHeatingPort &) = default;
  ~HubHeatingPort() = default;  ///< Protected and non-virtual: nothing deletes a hub through its port.
};

/// @brief What the hub-level entities and the automation classes need from the hub: pairing, scanning, the arming
/// switches, the one-way sender, the device event and pairing result text, the management actions and the event
/// exit, and the LR1121 update.
/// @ingroup hioc_hub
///
/// A callback setter holds one callback; a second call replaces the first, as only one entity of each kind
/// exists per hub. The one-way report callbacks are a list, one entry per controller identity.
class HubControlPort {
 public:
  // === Pairing and scanning ===

  /// @brief Queue a discovery and pairing attempt. A press handled shortly after the end of an attempt is
  /// dropped, because the device has usually left its pairing mode by then.
  virtual void queue_discover_and_pair() = 0;

  /// @brief Run the roll-call of paired devices and publish its report. Blocks the main loop for the
  /// duration of the sweep and does nothing but report a failure while the radio is busy.
  virtual void trigger_scan_paired_devices() = 0;

  /// @brief Register the callback that runs after every pairing attempt.
  /// @param cb Called with no arguments.
  virtual void set_pairing_result_callback(std::function<void()> cb) = 0;

  /// @brief Describe the most recent pairing attempt as one structured line for the result text sensor.
  [[nodiscard]] virtual std::string pairing_result_text() const = 0;

  // === Arming switches ===

  /// @brief Arm or disarm the key extraction responder, which lets the user's existing hub pair to this
  /// one and take over its keys. The hub disarms it again by itself after a timeout.
  /// @param armed Desired state.
  virtual void set_key_extraction_armed(bool armed) = 0;

  /// @brief Register the callback that reports every change of the key extraction armed state, including
  /// those the hub makes itself.
  /// @param cb Called with the new state.
  virtual void set_key_extraction_armed_callback(std::function<void(bool)> cb) = 0;

  /// @brief Arm or disarm the one-way key adoption listener, which reports one overheard enrollment
  /// broadcast and then disarms itself. Receive only.
  /// @param armed Desired state.
  virtual void set_oneway_key_adoption_armed(bool armed) = 0;

  /// @brief Register the callback that reports every change of the one-way key adoption armed state,
  /// including those the hub makes itself.
  /// @param cb Called with the new state.
  virtual void set_oneway_key_adoption_armed_callback(std::function<void(bool)> cb) = 0;

  // === One-way ===

  /// @brief Queue a one-way button action, sent as the given controller identity.
  /// @param controller_id Handle of the identity.
  /// @param action Button action to send.
  /// @return The operation's ticket (never 0): the report of this command carries it, so the caller can tell it from
  ///         the reports of other commands of the same identity. Callers that do not wait for a report ignore it.
  virtual uint32_t send_oneway_action(const std::string &controller_id, OneWayButtonAction action) = 0;

  /// @brief Queue a one-way position frame, sent as the given controller identity.
  /// @param controller_id Handle of the identity.
  /// @param position Target position 0-100 (0 fully open or on, 100 fully closed or off), as the user means it; the
  ///        transmitter mirrors it on the wire for an inverted identity.
  /// @param tilt A slat tilt 0-100 (0 closed, 100 open) that goes out in the same frame, never mirrored; none for the
  ///        plain position frame. A tilt for an identity whose kind lacks the capability ONEWAY_TILT
  ///        (oneway_identity_tilts()) queues nothing: the hub logs and returns 0.
  ///        The blind travels first and then sets its slats (three blinds, pull request #306).
  /// @return The operation's ticket, as send_oneway_action(); 0 when nothing was queued.
  virtual uint32_t send_oneway_position(const std::string &controller_id, uint8_t position,
                                        std::optional<uint8_t> tilt) = 0;

  /// @brief Queue a one-way absolute slat tilt frame, sent as the given controller identity.
  /// @details An identity whose kind lacks the capability ONEWAY_TILT (oneway_identity_tilts()) and an unknown handle
  ///          queue nothing: the hub logs and returns 0. The tilt is never mirrored for an inverted identity.
  /// @param controller_id Handle of the identity.
  /// @param tilt Target tilt 0-100 (0 closed, 100 open).
  /// @return The operation's ticket as send_oneway_action(); 0 when nothing was queued.
  virtual uint32_t send_oneway_tilt(const std::string &controller_id, uint8_t tilt) = 0;

  /// @brief Queue a one-way enrollment of the given controller identity.
  /// @param controller_id Handle of the identity.
  virtual void send_oneway_enroll(const std::string &controller_id) = 0;

  /// @brief Subscribe to the report that follows every one-way command attempt, successful or not.
  /// @param callback Called for every attempt of every identity; a subscriber filters for its own.
  virtual void add_oneway_command_report_callback(OneWayCommandReportFn callback) = 0;

  /// @brief Subscribe to the presses of given one-way remotes that the hub hears.
  ///
  /// One call per logical press, after the hub's duplicate filter: the repeats of one burst arrive once, and two
  /// quick presses of one button arrive twice. Only a frame that carries a command is delivered. The hub sends
  /// nothing for a press; it is a report of what was heard. A remote that is not listed is never delivered.
  /// @param senders Source addresses of the remotes, as six upper-case hexadecimal characters.
  /// @param callback Called for each press of a listed sender.
  virtual void add_oneway_press_callback(std::vector<std::string> senders, OneWayPressFn callback) = 0;

  /// @brief Whether a one-way identity mirrors open and close on the wire (effective_inverted()): the way to read
  /// the wire values of its commands and of the presses of its remotes as the user means them.
  /// @param controller_id Handle of the identity.
  /// @return true for an inverted identity; false for any other, including an unknown handle.
  [[nodiscard]] virtual bool oneway_identity_inverted(const std::string &controller_id) const = 0;

  /// @brief Whether a one-way identity's kind takes a tilt frame (device_feature::ONEWAY_TILT): the one question the
  /// tilt slider, the tilt reading of a followed frame and the actions ask.
  /// @param controller_id Handle of the identity.
  /// @return true for an identity of a kind with the capability; false for any other, including an unknown handle.
  [[nodiscard]] virtual bool oneway_identity_tilts(const std::string &controller_id) const = 0;

  // === Management actions and events ===

  /// @brief Start a management action by name, as the Home Assistant action of the same name does.
  /// @details The one function that starts every action: the result is logged and published to the event exit like
  ///          any other. A probe action without `diagnostic_probes: true`, an unknown name and a wrong argument
  ///          count give a failed result.
  /// @param name Action name, e.g. "rename_device".
  /// @param args The arguments as strings, one per argument name of the action.
  virtual void run_management_action(const std::string &name, const std::vector<std::string> &args) = 0;

  /// @brief Attach a listener to the hub's event exit (action results and remote presses).
  /// @param listener The listener; must outlive the hub, as a listener the firmware keeps for its whole run.
  virtual void add_event_listener(HubEventListener &listener) = 0;

  // === Device events ===

  /// @brief The most recent device event as text, or an empty string before the first one.
  [[nodiscard]] virtual const std::string &last_device_event() const = 0;

  /// @brief Register the callback that runs after every recorded device event.
  /// @param cb Called with no arguments.
  virtual void set_device_event_callback(std::function<void()> cb) = 0;

  /// @brief Register a callback that runs when the radio driver's state changed (it failed, recovered, reports other
  /// firmware or entered its loader), and once after the hub's setup. Runs in the hub's loop, never inside radio work;
  /// the callback reads what it needs from the port. Any number of subscribers.
  /// @param callback Called with no arguments.
  virtual void add_radio_state_callback(std::function<void()> callback) = 0;

#ifdef IOHOME_COPROCESSOR_FIRMWARE_UPDATE
  // === Co-processor update ===

  /// @brief The co-processor update button: the first press arms the confirmation, a second within its window runs the
  /// update. Ignored while radio work runs.
  virtual void trigger_coprocessor_firmware_update() = 0;
  /// @brief One line on the co-processor's firmware: the version it runs and whether the carried image differs.
  [[nodiscard]] virtual std::string coprocessor_firmware_status() const = 0;
#endif

#ifdef IOHOME_LR1121_FIRMWARE_UPDATE
  // === LR1121 update ===

  /// @brief Run the LR1121 transceiver firmware update. Ends in a radio restart or a reboot.
  virtual void trigger_lr1121_firmware_update() = 0;

#ifdef IOHOME_LR1121_BOOTLOADER_UPDATE
  /// @brief Allow or forbid the irreversible bootloader rewrite for the next update. A permission only.
  /// @param allowed Desired state.
  virtual void set_bootloader_rewrite_allowed(bool allowed) = 0;
#endif
#endif

 protected:
  HubControlPort() = default;
  HubControlPort(const HubControlPort &) = default;
  HubControlPort &operator=(const HubControlPort &) = default;
  ~HubControlPort() = default;  ///< Protected and non-virtual: nothing deletes a hub through its port.
};

}  // namespace home_io_control
}  // namespace esphome
