#include "hub_internal.h"

#include "decisions_automation_lock.h"
#include "decisions_oneway.h"
#include "hub_event_fields.h"
#include "proto_commands.h"
#include "proto_device_kinds.h"

#include <algorithm>
#include <optional>

/// @file hub_oneway_follow.cpp
/// @brief Following of one-way remotes: linked devices, optimistic state, polls, mode switches and the sender event.
/// @ingroup hioc_hub
///
/// A one-way frame carries no answer, so the hub follows what it heard: it decodes the frame, drops the repeats of one
/// press, fires the sender event for an exposed sender, moves the linked devices' shown state ahead of their answer and
/// schedules the polls that confirm it. The same following runs for the hub's own one-way commands.

namespace esphome {
namespace home_io_control {

std::vector<std::string> IOHomeControlComponent::resolve_1w_target_devices_(const OneWayFrameInfo &info,
                                                                            const std::string &src_id) const {
  std::vector<std::string> devices;
  if (const std::vector<std::string> *id_linked = this->registry_.linked_devices(src_id)) {
    devices = *id_linked;
  }
  if (info.address_class == AddressClass::BROADCAST_TYPE && info.target_type != DeviceType::UNKNOWN) {
    if (const std::vector<std::string> *class_linked = this->registry_.linked_devices_for_class(info.target_type)) {
      for (const auto &device_id : *class_linked) {
        if (std::find(devices.begin(), devices.end(), device_id) == devices.end())
          devices.push_back(device_id);
      }
    }
  }
  return devices;
}

void IOHomeControlComponent::follow_linked_remote_press_(const OneWayFrameInfo &info, const std::string &src_id) {
  // Id-linked devices plus, for a typed broadcast, class-linked devices — deduplicated so a
  // device linked both ways is only touched once per press.
  const std::vector<std::string> devices = this->resolve_1w_target_devices_(info, src_id);
  // A known report moves nothing: reading the motors after it would only wake them (ADR 0080). Every other frame,
  // including one the hub does not know, is followed as a possible press. The log line names only a report that
  // reaches linked devices, so an unlinked remote's reports stay out of the log beyond the frame line.
  if (decisions::follow_for_linked_remote_frame(info) == decisions::LinkedRemoteFollow::NOTHING) {
    if (!devices.empty())
      ESP_LOGD(detail::TAG, "1W %s: report, linked devices are not read", src_id.c_str());
    return;
  }
  this->follow_press_on_devices_(info, devices);
  this->apply_mode_switch_(info, devices);
}

void IOHomeControlComponent::apply_mode_switch_(const OneWayFrameInfo &info, const std::vector<std::string> &devices) {
  // Whoever flipped the switch locked or freed the motors it is paired to right now, so the linked covers follow at
  // once instead of at the next answer to a command at automation priority.
  for (const auto &device_id : devices) {
    const IoDevice *dev = this->registry_.get(device_id);
    if (dev == nullptr || !detail::known_device_matches_entity_class(*dev, DeviceCapabilityClass::COVER))
      continue;
    this->automation_lock_.set_lock(device_id,
                                    decisions::automation_lock_after(dev->automation_lock, info.mode_switch));
  }
}

void IOHomeControlComponent::follow_press_on_devices_(const OneWayFrameInfo &info,
                                                      const std::vector<std::string> &target_devices) {
  const bool is_stop = this->apply_optimistic_linked_state_(info, target_devices);
  this->schedule_device_polls_(target_devices, is_stop ? 0 : this->tuning_.remote_activity_poll_delay_ms);
  // After the polls: scheduling them restarts the tracking window, which drops the settle mark.
  if (is_stop) {
    for (const auto &device_id : target_devices) {
      const IoDevice *dev = this->registry_.get(device_id);
      if (dev != nullptr && !decisions::frame_type_mismatches(info, *dev))
        this->note_stop_reached_(device_id);
    }
  }
  // The polls just scheduled make the radio deaf to a press that starts while they run, so a
  // catch-up read of every linked device follows the burst when it is switched on (ADR 0080).
  if (!target_devices.empty() && this->tuning_.remote_activity_catchup_poll_ms != 0)
    this->poll_policy_.on_linked_remote_activity();
}

void IOHomeControlComponent::follow_own_oneway_command_(const OneWayCommandReport &report) {
  if (!decisions::follows_own_oneway_command(report.transmitted, report.wire.has_intent))
    return;
  // The identity's address is the source of its own frames, which is how its drives: are keyed. Only
  // those devices follow: a class-linked remote's devices are not this identity's to move.
  const std::vector<std::string> *driven = this->registry_.linked_devices(node_id_to_string(report.wire.src));
  if (driven != nullptr)
    this->follow_press_on_devices_(report.wire, *driven);
}

bool IOHomeControlComponent::apply_optimistic_linked_state_(const OneWayFrameInfo &info,
                                                            const std::vector<std::string> &device_ids) {
  if (!info.has_intent)
    return false;

  const bool is_stop = info.main0 == POS_STOP;
  const std::optional<float> target = is_stop ? std::nullopt : oneway_intent_to_target(info.main0, info.main1);

  for (const auto &device_id : device_ids) {
    IoDevice *dev = this->registry_.get(device_id);
    if (dev != nullptr && decisions::frame_type_mismatches(info, *dev)) {
      continue;  // Type mismatch: still polled by schedule_device_polls_(), just not moved optimistically.
    }
    // Evidence first: the overlay calls below notify entity callbacks, and `dev` is not touched after
    // them. A STOP's own evidence rule is note_stop_reached_(), run by the caller after the polls.
    if (is_stop) {
      this->registry_.apply_optimistic_stop(device_id);
    } else if (target.has_value()) {
      // Unlike our own commands, this movement was really started by a remote the device heard, so
      // it is evidence of travel even where the optimistic overlay is disabled.
      if (dev != nullptr)
        note_moving_evidence(*dev, millis());
      this->registry_.apply_optimistic_target(device_id, *target);
    }
  }
  return is_stop;
}

void IOHomeControlComponent::maybe_fire_sender_event_(const OneWayFrameInfo &info, bool linked,
                                                      const std::string &src_id) {
  if (!info.has_intent)
    return;
  // All overheard 1W traffic is DEBUG-logged regardless (see log_1w_remote_frame()); the HA event
  // additionally requires the sender to be on the `exposed_senders` allowlist, since 1W broadcasts
  // carry no ownership marker and this radio may overhear a neighbor's remote (or sensor) as
  // easily as the user's own. DEBUG-log the reason it did or didn't fire so a live log capture is
  // enough to diagnose a misconfigured allowlist vs. a disconnected API (or a build without one).
  const char *event_name = hub_event_name(HubEventKind::SENDER_EVENT);
  if (!this->hub_events_.wanted(HubEventKind::SENDER_EVENT)) {
    // A build without `api:` has no link to connect, so it says that instead of blaming a connection.
    if (NativeApiLink::available()) {
      ESP_LOGD(detail::TAG, "1W sender %s has intent but the API is not connected, skipping %s", src_id.c_str(),
               event_name);
    } else {
      ESP_LOGD(detail::TAG, "1W sender %s has intent but this build has no api:, skipping %s", src_id.c_str(),
               event_name);
    }
    return;
  }
  if (!this->oneway_receiver_.is_exposed(src_id)) {
    ESP_LOGD(detail::TAG, "1W sender %s has intent but is not in exposed_senders, skipping %s", src_id.c_str(),
             event_name);
    return;
  }
  ESP_LOGD(detail::TAG, "Firing %s for sender %s", event_name, src_id.c_str());
  this->hub_events_.emit(HubEventKind::SENDER_EVENT, detail::build_sender_event_data(info, linked));
}

// A 1W remote broadcasts commands to a typed device-class address (e.g., "all awnings"). The frame is
// decoded for logging and the sender event, then follows linked_remotes handling, which may schedule
// a status poll for devices this remote controls. The order of the steps matters and is kept: see the
// comments inline.
void IOHomeControlComponent::handle_oneway_frame_(const IoFrame &frame, uint32_t now, int16_t rssi_dbm) {
  const std::string src_id = node_id_to_string(frame.src);

  // Any 1W frame means a remote is transmitting right now, duplicate or not — note it before the
  // duplicate filter so loop() keeps background polls off the radio for the rest of the burst. A
  // pairing-gesture sighting is remembered the same way, so a repeated gesture frame still refreshes
  // its timestamp (issue #27/#65; OneWayReceiver::note_frame() explains why the discovery
  // telemetry window alone does not catch it).
  this->oneway_receiver_.note_frame(frame, now, rssi_dbm);

  // Decode once and reuse for the duplicate key, logging and (when it carries a command intent) the
  // sender HA event, so a physical remote press (or sensor trigger) can drive automations directly.
  // The decode must happen *before* the duplicate filter: a move and a stop share the CMD_EXECUTE
  // command byte and are told apart only by the decoded intent, which is part of the key.
  const OneWayFrameInfo info = decode_1w_frame(frame);

  // Opt-in, receive-only 1W key adoption (oneway_key_adoption.cpp). Both calls sit after
  // the parse and before the duplicate filter so an add-controller broadcast is seen even when its
  // repeats would collapse into one logical press. Both self-gate on armed, so the disarmed
  // path is unchanged; they observe the frame rather than consuming it, and execution always
  // continues into the normal logging path below. Order matters only in that the class
  // observation must be recorded before an adoption can consume it.
  this->oneway_key_adoption_.record_observed_class(info);
  this->oneway_key_adoption_.try_adopt(frame);

  // 1W remotes repeat each command 4× across channels: one logical press per
  // remote and rolling sequence (or, without one, per remote+command+intent) reaches the steps below.
  if (!this->oneway_receiver_.is_new_press(frame, info, now))
    return;

  const std::vector<std::string> *linked = this->registry_.linked_devices(src_id);
  detail::log_1w_remote_frame(info, linked);
  this->maybe_fire_sender_event_(info, linked != nullptr && !linked->empty(), src_id);
  this->follow_linked_remote_press_(info, src_id);
  this->notify_oneway_press_subscribers_(info, src_id);
}

void IOHomeControlComponent::notify_oneway_press_subscribers_(const OneWayFrameInfo &info, const std::string &src_id) {
  if (!info.has_intent)
    return;
  for (const auto &subscription : this->oneway_press_subscriptions_) {
    if (std::find(subscription.senders.begin(), subscription.senders.end(), src_id) != subscription.senders.end())
      subscription.callback(info);
  }
}

void IOHomeControlComponent::drain_overheard_oneway_frames_() {
  if (!this->oneway_receiver_.has_kept())
    return;
  KeptOneWayFrame kept;
  while (this->oneway_receiver_.pop_kept(kept))
    this->handle_oneway_frame_(kept.frame, kept.heard_ms, kept.rssi_dbm);
}

}  // namespace home_io_control
}  // namespace esphome
