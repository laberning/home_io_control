#pragma once

/// @file device_registry.h
/// @brief Per-hub device table, update-callback fan-out, and linked-remote map.
/// @ingroup hioc_devices
///
/// DeviceRegistry owns the per-hub device table, the update-callback list, and the
/// linked-remote map. Keeping them in one class lets the polling loop, status
/// engine, and pairing flow share a single, testable source of truth without
/// knowing about each other.

#include "proto_device_kinds.h"
#include "device_model.h"

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace esphome {
namespace home_io_control {

/// Callback type invoked when a device's state changes.
using DeviceUpdateCallback = std::function<void(const std::string &device_id, const IoDevice &device)>;

/// YAML-declared device metadata for registration; defaults match an undeclared device.
/// A new per-device attribute is a new field with a default here, not a new `add()` overload.
struct DeviceConfig {
  DeviceType type{DeviceType::UNKNOWN};  ///< Device type from YAML declaration.
  uint8_t subtype{0};                    ///< Device subtype byte.
  DeviceModel model{DeviceModel::NONE};  ///< YAML `io_model:`; NONE when not declared.
  DeviceCapabilityClass entity_class{
      DeviceCapabilityClass::UNKNOWN};  ///< Class of the declaring entity; decides
                                        ///< the features of a kind the type table does not know.
  std::optional<bool> invert_override =
      std::nullopt;             ///< YAML `invert_position:` when declared; the kind's default otherwise.
  bool dimmable{false};         ///< YAML `dimmable: true` of a light.
  bool optimistic_state{true};  ///< Whether `apply_optimistic_target`/`apply_optimistic_stop` may fire.
  TravelSpeed travel_speed{TravelSpeed::MOTOR_DEFAULT};  ///< Speed profile of position moves.
  /// YAML `low_power:` when declared (a declared `false` stands); empty when the device declares none and the
  /// band's default applies (DeviceRegistry::set_low_power_default()). The target is a low-power / duty-cycled
  /// receiver when true: directed frames set CTRL1_LOW_POWER and use the long wake-up preamble.
  std::optional<bool> low_power = std::nullopt;
  bool automation_lock_read{false};  ///< `automation_lock: true` declared: the hub reads the device's lock (ADR 0156).
  bool battery_entities{false};      ///< `battery: true` declared: the battery entities exist for this device.
  bool has_system_key{false};        ///< `system_key:` declared: the device keeps a key of its own.
  uint8_t system_key[AES_KEY_SIZE]{};  ///< That key; meaningful only when `has_system_key`. Never logged.
};

/// Where a registered device's `low_power` value comes from.
enum class LowPowerSource : uint8_t {
  DECLARED,      ///< The device's YAML declares `low_power:` (true or false).
  BAND_DEFAULT,  ///< The YAML declares none: the radio's band decides (IoBand::low_power_by_default).
};

/// Owns the per-hub device table, update callbacks, and linked-remote associations.
///
/// All of the hub's add/get/subscribe/notify operations go through this class —
/// IOHomeControlComponent holds no device state of its own.  The class has no
/// ESPHome dependencies beyond logging and is directly host-testable.
/// @ingroup hioc_devices
class DeviceRegistry {
 public:
  /// Set the `low_power` value of a device that declares none: the band's default
  /// (IoBand::low_power_by_default). The hub sets it right after it builds the radio, before any entity
  /// registers its device; devices already registered keep the value they have.
  /// @param low_power_by_default The radio's band default.
  void set_low_power_default(bool low_power_by_default) { this->low_power_default_ = low_power_by_default; }

  /// Where the `low_power` value of @p device_id comes from.
  /// @return DECLARED for an unknown device, and for a device that is not registered from YAML.
  [[nodiscard]] LowPowerSource low_power_source(const std::string &device_id) const {
    return this->low_power_from_band_.count(device_id) != 0 ? LowPowerSource::BAND_DEFAULT : LowPowerSource::DECLARED;
  }

  /// Register a device by ID with default metadata (UNKNOWN type, subtype 0, no overrides).
  /// No-op when @p device_id is already registered.  Warns and returns when the hex string is invalid.
  /// @param device_id Hexadecimal node ID string (e.g. "ABC123").
  void add(const std::string &device_id);

  /// Register a device with full YAML-derived metadata.
  /// No-op when @p device_id is already registered.  Warns and returns when the hex string is invalid.
  /// @param device_id Hexadecimal node ID string.
  /// The record's features are resolved from the declared kind and overrides (resolve_device_features()).
  /// @param cfg       Device type/subtype/overrides/optimistic-state metadata.
  void add(const std::string &device_id, const DeviceConfig &cfg);

  /// Insert or overwrite a device entry without deduplication or hex-validation checks.
  /// Used by the pairing flow which already validated the device during discovery. A record already
  /// stored under the ID hands its YAML overrides (entity class, `invert_position:`, `dimmable:`, `io_model:`,
  /// `optimistic_state:`, the travel speed, the temperature range of `min_temperature:` / `max_temperature:`) and its
  /// reading store (IoDevice::reading_values and zone_reading_values: the values, which readings the YAML asks for,
  /// which the device does not have) and its run lengths (IoDevice::run_lengths) to the new one, so a re-pair does not
  /// blank the card, stop a reading entity or fall back to a default. `low_power` stays set when either record has it
  /// (the YAML's declaration or the new record's discovery flags); with no record stored under the ID, the band's
  /// default is added to the discovery flags. The new record's features are resolved before it is stored.
  /// @param device_id Hexadecimal node ID string.
  /// @param device    Fully-built device to store.
  void put(const std::string &device_id, IoDevice device);

  /// Retrieve a registered device by ID.
  /// @return Pointer to the stored IoDevice, or nullptr when not found.
  [[nodiscard]] IoDevice *get(const std::string &device_id);

  /// Retrieve a device the YAML declares, ignoring one a pairing added in this boot.
  ///
  /// A device a pairing registered (IoDevice::registered_by_pairing) is controllable until reboot but
  /// still needs its YAML block, so roll-call reports treat it as unknown and a later pairing may
  /// replace its record.
  /// @return Pointer to the stored IoDevice, or nullptr when not found or added by a pairing.
  [[nodiscard]] IoDevice *get_declared(const std::string &device_id);

  /// Remove a device a pairing added in this boot. A device the YAML declares is never removed.
  /// @param device_id Hexadecimal node ID string.
  /// @return true when a record was removed.
  bool remove_registered_by_pairing(const std::string &device_id);

  /// Select a device's travel speed. A declared preference with no protocol readback — nothing on
  /// the wire reports which speed a device is moved with.
  /// @param device_id Hexadecimal node ID string.
  /// @param speed     Speed profile of the device's position moves.
  void set_travel_speed(const std::string &device_id, TravelSpeed speed);

  /// Register a callback that fires whenever a device's state changes.
  /// @param cb Callable with signature void(const std::string &device_id, const IoDevice &device).
  void subscribe(DeviceUpdateCallback cb);

  /// Invoke all registered callbacks for @p device_id.
  /// No-op when @p device_id is not in the registry.
  /// @param device_id Device whose state just changed.
  void notify(const std::string &device_id);

  /// Record that a remote node controls a registered device.
  /// When activity from the remote is overheard, a status poll is scheduled for the linked device.
  /// @param remote_id Node ID of the remote control.
  /// @param device_id Node ID of the device it controls.
  void add_linked_remote(const std::string &remote_id, const std::string &device_id);

  /// Retrieve the list of device IDs linked to a remote.
  /// @return Pointer to the device-ID list, or nullptr when the remote is unknown.
  [[nodiscard]] const std::vector<std::string> *linked_devices(const std::string &remote_id) const;

  /// Record that a remote's typed-broadcast presses (e.g. "all awnings") should also apply to
  /// @p device_id, matching how 1W remotes address a device class rather than a single node.
  /// Independent of add_linked_remote()'s id-keyed map — a device may be linked both ways;
  /// callers dedup (see IOHomeControlComponent's 1W dispatch) so it is only touched once per press.
  /// @param type      Device class the broadcast targets.
  /// @param device_id Node ID of the device to add to that class.
  void add_linked_remote_class(DeviceType type, const std::string &device_id);

  /// Retrieve the list of device IDs linked to a device class.
  /// @return Pointer to the device-ID list, or nullptr when no device is linked to that class.
  [[nodiscard]] const std::vector<std::string> *linked_devices_for_class(DeviceType type) const;

  /// Every device with a `linked_remotes` entry, by remote id or by `class:`, once each, sorted.
  [[nodiscard]] std::vector<std::string> all_linked_devices() const;

  /// Set an optimistic target position ahead of a confirming poll/response, and notify.
  ///
  /// No-op (and returns false) when the device is unknown or has `optimistic_state == false`.
  /// Never touches `position` — only the caller's later poll/response settles that. Used by
  /// both the 1W linked-remote path and HA-issued 2W cover commands so the entity shows
  /// movement direction immediately instead of only after the confirming update arrives.
  /// @param device_id         Device to update.
  /// @param target_io_position Target position in IO units (0=open, 100=closed).
  /// @return true if the optimistic state was applied.
  bool apply_optimistic_target(const std::string &device_id, float target_io_position);

  /// Predict that a device has stopped (e.g. on STOP), and notify.
  ///
  /// No-op (and returns false) when the device is unknown or has `optimistic_state == false`.
  /// Records a `Motion::STOPPED` prediction rather than merely withdrawing the position
  /// prediction: a bare withdrawal would fall back to an observed `is_stopped == false` and keep
  /// the HA cover animating. The prediction is superseded by the next decoded status.
  /// @param device_id Device to update.
  /// @param restorable True for a STOP this hub is about to send: a movement prediction it
  ///        replaces is kept so rollback_optimistic() can bring it back if the STOP fails. False
  ///        for a stop that cannot fail from the hub's side (an overheard remote's STOP).
  /// @return true if the optimistic stop was applied.
  bool apply_optimistic_stop(const std::string &device_id, bool restorable = false);

  /// Set an optimistic slat angle ahead of a confirming poll, and notify.
  ///
  /// No-op (and returns false) when the device is unknown, has `optimistic_state == false`, or is
  /// not a tilt-capable type. Nothing else can fill the gap: unlike a position command, a tilt
  /// command's own reply carries no slat angle this hub can use. The EXECUTE ack lays its payload
  /// out differently from a status reply and is not decoded for tilt at all (see the offset
  /// constants in hub_status_layout.h and
  /// tests/corpus/captures/exchange/tilt_cover_exchange_ack_tilt_block*.yaml), so without this the
  /// entity would keep showing the pre-command angle until the next status poll seconds later.
  ///
  /// Deliberately records no movement prediction, unlike apply_optimistic_target(): the HA
  /// movement animation is derived from main-position delta, and a tilt-only command does not move
  /// the main position — predicting motion would animate an open/close that is not happening. The
  /// EXECUTE ack settles `is_stopped` from the wire a fraction of a second later.
  /// @param device_id   Device to update.
  /// @param tilt_percent Slat angle in the same percent scale as `IoDevice::tilt` (0-100).
  /// @return true if the optimistic tilt was applied.
  bool apply_optimistic_tilt(const std::string &device_id, float tilt_percent);

  /// Withdraw every prediction for a device after the command that produced them failed, and notify.
  ///
  /// Self-guarding: an empty overlay means nothing was predicted (including every device configured
  /// `optimistic_state: false`, whose apply_* calls all no-op), so there is nothing to withdraw and
  /// no reason to republish. Never touches an observed field — the device did not move, so its last
  /// reported position remains correct and stays on display.
  ///
  /// A failed restorable STOP (apply_optimistic_stop()) is the exception: the device keeps doing
  /// what it was doing, so the movement prediction the STOP replaced comes back, and every other
  /// prediction is withdrawn as usual. Without that the entity would fall back to an observation
  /// that, on a device reporting nothing mid-travel, reads "moving, target = position" and shows
  /// as idle.
  /// @param device_id Device whose failed command's predictions should be withdrawn.
  /// @param failed_stop True when the failed command is a STOP. Only then does the replaced
  ///        movement come back; any other failed command (e.g. a tilt run ahead of a still-queued
  ///        STOP) withdraws everything.
  /// @return true if a prediction was withdrawn or restored.
  bool rollback_optimistic(const std::string &device_id, bool failed_stop = false);

  /// Mark a device's STOP as delivered: a later rollback must not restore the movement it
  /// replaced. Leaves every prediction in place. No-op for an unknown device.
  /// @param device_id Device that accepted the STOP.
  void confirm_optimistic_stop(const std::string &device_id);

  /// @return Number of registered devices.
  [[nodiscard]] size_t size() const { return devices_.size(); }

  /// @return Number of distinct linked-remote entries.
  [[nodiscard]] size_t linked_remote_count() const { return linked_remotes_.size(); }

  /// Invoke @p fn(remote_id, device_id_list) for every linked-remote entry.
  /// @param fn Callable receiving the remote ID and its associated device ID list.
  void for_each_linked_remote(
      const std::function<void(const std::string &, const std::vector<std::string> &)> &fn) const;

  /// Mutable begin iterator over (device_id, IoDevice) pairs (supports range-for in the poll loop).
  std::map<std::string, IoDevice>::iterator begin() { return devices_.begin(); }
  /// Mutable end iterator over (device_id, IoDevice) pairs.
  std::map<std::string, IoDevice>::iterator end() { return devices_.end(); }

 private:
  std::map<std::string, IoDevice> devices_;
  bool low_power_default_{false};  ///< Band default for a device that declares no `low_power:`.
  /// Devices whose `low_power` value is the band default, not a declaration (low_power_source()).
  std::set<std::string> low_power_from_band_;
  std::vector<DeviceUpdateCallback> callbacks_;
  std::map<std::string, std::vector<std::string>> linked_remotes_;
  std::map<DeviceType, std::vector<std::string>> linked_remote_classes_;
};

}  // namespace home_io_control
}  // namespace esphome
