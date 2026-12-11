#include "hub_internal.h"

#include "decisions_attempts.h"
#include "decisions_exchange.h"
#include "decisions_pairing.h"
#include "decisions_registers.h"
#include "decisions_status.h"
#include "proto_commands.h"

#include <cstring>
#include <optional>

/// @file hub_receive.cpp
/// @brief Routing of a received packet and the handling of other controllers' frames.
/// @ingroup hioc_hub
///
/// process_received_packet_() is the one entry for every frame the idle radio hears. It hands the frame on in a fixed
/// order: key extraction, a one-way remote (hub_oneway_follow.cpp), our own acknowledged status updates (applied by
/// hub_status.cpp), device events, overheard status, and last the requests of other controllers, which may arm a
/// status poll of our own but whose content is never applied (ADR 0022).

namespace esphome {
namespace home_io_control {

void IOHomeControlComponent::act_on_foreign_frame_(const std::string &device_id, ForeignFrameKind kind,
                                                   const std::string &controller, uint8_t cmd) {
  const IoDevice *dev = this->get_device(device_id);
  if (dev == nullptr || !detail::device_reads_status(*dev))
    return;  // a device with no status read is never polled after another controller's traffic
  const uint32_t now = millis();
  const char *what = kind == ForeignFrameKind::DEVICE_CHALLENGE_TO_OTHER ? "challenge" : command_name(cmd);
  switch (this->poll_policy_.on_foreign_frame(device_id, kind, controller, cmd, now, dev->last_status)) {
    case ForeignAction::ARM:
      ESP_LOGD(detail::TAG, "rx remote_activity device=%s controller=%s %s(0x%02X): scheduling status poll",
               device_id.c_str(), controller.c_str(), what, cmd);
      this->begin_status_poll_tracking_(device_id, 0);
      this->schedule_status_poll_(device_id, REMOTE_ACTIVITY_STATUS_POLL_DELAY_MS);
      break;
    case ForeignAction::PUSH_PENDING:
      ESP_LOGD(detail::TAG, "rx remote_activity device=%s controller=%s %s(0x%02X): poll pending, pushed out",
               device_id.c_str(), controller.c_str(), what, cmd);
      this->schedule_status_poll_(device_id, REMOTE_ACTIVITY_STATUS_POLL_DELAY_MS);
      break;
    case ForeignAction::IGNORE:
      ESP_LOGD(detail::TAG, "rx remote_activity device=%s controller=%s %s(0x%02X): %s, no poll", device_id.c_str(),
               controller.c_str(), what, cmd,
               kind == ForeignFrameKind::DEVICE_CHALLENGE_TO_OTHER
                   ? "answers a heard read"
                   : "a read, and the device was read in the last 10 min");
      break;
  }
}

void IOHomeControlComponent::note_foreign_challenge_(const IoFrame &frame) {
  // A registered device challenging another controller: a write whose request frame was missed
  // looks exactly like this, so the policy decides whether it warrants a poll.
  if (frame.cmd != CMD_CHALLENGE_REQ || memcmp(frame.dst, this->node_id_, NODE_ID_SIZE) == 0)
    return;
  const std::string challenger = node_id_to_string(frame.src);
  if (this->get_device(challenger) == nullptr)
    return;
  this->act_on_foreign_frame_(challenger, ForeignFrameKind::DEVICE_CHALLENGE_TO_OTHER, node_id_to_string(frame.dst),
                              frame.cmd);
}

bool IOHomeControlComponent::read_after_pushed_register_write_(const IoFrame &frame) {
  const std::optional<decisions::PushedRegisterWrite> push = decisions::pushed_register_write(frame, this->node_id_);
  if (!push.has_value())
    return false;
  char value_hex[FRAME_LOG_HEX_BUFFER_SIZE];
  bytes_to_hex(push->value.data(), static_cast<uint8_t>(push->value.size()), value_hex, sizeof(value_hex));
  const decisions::PushSourceCandidates candidates = decisions::push_source_candidates(frame.src);
  for (size_t i = 0; i < candidates.count; i++) {
    const std::string device_id = node_id_to_string(candidates.nodes[i].data());
    // A device that is sent no status read falls through as an unhandled frame: there is nothing to read.
    if (const IoDevice *dev = this->get_device(device_id); dev == nullptr || !detail::device_reads_status(*dev))
      continue;
    // Nothing is transmitted and nothing of the frame is stored: the shown state changes with the read's answer only.
    if (i == 0) {
      ESP_LOGD(detail::TAG, "Device %s pushed register 0x%02X%02X = %s: reading it", device_id.c_str(), push->reg_hi,
               push->reg_lo, value_hex);
    } else {
      ESP_LOGD(detail::TAG, "Device %s (via %s) pushed register 0x%02X%02X = %s: reading it", device_id.c_str(),
               node_id_to_string(frame.src).c_str(), push->reg_hi, push->reg_lo, value_hex);
    }
    this->queue_request_device_status(device_id);
    return true;
  }
  return false;
}

bool IOHomeControlComponent::act_on_overheard_request_(const IoFrame &frame) {
  // Another controller's frame to a registered device (e.g. a gateway commanding a shutter we also
  // control). Our own frames are never foreign.
  const std::string dst_id = node_id_to_string(frame.dst);
  if (this->get_device(dst_id) != nullptr && memcmp(frame.src, this->node_id_, NODE_ID_SIZE) != 0) {
    this->act_on_foreign_frame_(dst_id, ForeignFrameKind::REQUEST_TO_DEVICE, node_id_to_string(frame.src), frame.cmd);
    if (decisions::is_stop_request(frame))
      this->note_stop_reached_(dst_id);
    return true;
  }

  // A linked 2W controller whose commands target a device at an address we don't have registered.
  // 1W remotes are handled before this, via the CTRL0_PROTOCOL_1W check.
  const std::string src_id = node_id_to_string(frame.src);
  const std::vector<std::string> *linked = this->registry_.linked_devices(src_id);
  if (linked == nullptr)
    return false;
  // Copied: the helper may call back into code that touches the registry.
  const std::vector<std::string> devices = *linked;
  const bool is_stop = decisions::is_stop_request(frame);
  for (const auto &device_id : devices) {
    this->act_on_foreign_frame_(device_id, ForeignFrameKind::REQUEST_TO_DEVICE, src_id, frame.cmd);
    if (is_stop)
      this->note_stop_reached_(device_id);
  }
  return true;
}

/// @brief Log an overheard limitation request/reply decoded at DEBUG; any other frame is ignored.
static void log_overheard_limitation_read(const IoFrame &frame) {
  if (frame.cmd == CMD_LIMITATION_STATUS_REQ) {
    ESP_LOGD(detail::TAG, "rx %s", detail::describe_limitation_request(frame).c_str());
  } else if (frame.cmd == CMD_LIMITATION_STATUS_RESP) {
    ESP_LOGD(detail::TAG, "rx %s", detail::describe_limitation_reply(frame).c_str());
  }
}

void IOHomeControlComponent::on_overheard_frame(const IoFrame &frame, const RadioRxPacket & /*packet*/,
                                                int16_t rssi_dbm, uint32_t now) {
  // A data-transport frame of another controller that a wait of ours heard: a queued transfer read gives way to it.
  this->transfer_reader_.note_transfer_frame(frame, now);
  this->oneway_receiver_.keep_overheard(frame, now, rssi_dbm);
}

void IOHomeControlComponent::log_heard_controller_(const IoFrame &frame) {
  const std::string src_id = node_id_to_string(frame.src);
  if (!decisions::names_foreign_controller(frame, this->node_id_, this->registry_.get(src_id) != nullptr))
    return;
  if (!this->heard_sources_.should_log(frame.src, millis()))
    return;
  ESP_LOGI(detail::TAG, "Heard a request from %s: %s(0x%02X) to %s", src_id.c_str(), command_name(frame.cmd), frame.cmd,
           node_id_to_string(frame.dst).c_str());
}

void IOHomeControlComponent::handle_overheard_status_(const IoFrame &frame, uint8_t len) {
  const std::string src_id = node_id_to_string(frame.src);
  IoDevice *dev = this->get_device(src_id);
  if (dev == nullptr) {
    // Not from a device of ours: an ignored frame that stamps nothing; log_frame_issue() warns only when it is
    // addressed to this hub or a registered device.
    detail::log_frame_issue(this, this->node_id_, "rx", "unauthenticated_status_ignored", frame, len);
    return;
  }
  detail::update_link_health(*dev, this->radio_);
  const std::string dst_id = node_id_to_string(frame.dst);
  // A reply addressed to us reaches this point only outside an exchange (a late reply after the exchange gave up), so
  // it has its own wording and stays at DEBUG.
  const bool to_us = memcmp(frame.dst, this->node_id_, NODE_ID_SIZE) == 0;
  const uint32_t now = millis();
  if (!to_us && decisions::names_overheard_status(dev->last_overheard_named_ms, now)) {
    dev->last_overheard_named_ms = now != 0 ? now : 1;  // 0 means "never named"
    ESP_LOGI(
        detail::TAG,
        "Device %s answered another controller (%s): %s(0x%02X) not applied, only this hub's own reads set its state",
        src_id.c_str(), dst_id.c_str(), command_name(frame.cmd), frame.cmd);
    return;
  }
  ESP_LOGD(detail::TAG, "rx %s cmd=%s(0x%02X) src=%s dst=%s len=%u data_len=%u not applied",
           to_us ? "unsolicited_status" : "overheard_status", command_name(frame.cmd), frame.cmd, src_id.c_str(),
           dst_id.c_str(), len, frame.data_len);
}

void IOHomeControlComponent::process_received_packet_(const RadioRxPacket &packet) {
  IoFrame frame;
  if (!parse(packet.data, packet.len, frame)) {
    detail::log_component_capture(this->radio_, "parse_fail", packet.data, packet.len);
    return;
  }

  detail::log_component_capture(this->radio_, "parse_ok", packet.data, packet.len, &frame);

  // A data-transport frame of another controller to or from a device of ours: a queued transfer read gives way.
  this->transfer_reader_.note_transfer_frame(frame, millis());

  // === Key-extraction responder ("Recover System Key") ===
  // Runs before the exchange-internal drop below: a hub-issued 0x3C challenging our own 0x37 is
  // addressed to us and is ours to answer (key_extraction_responder.cpp). Self-gated on armed + our
  // throwaway ID: try_handle_frame() returns false immediately whenever it doesn't apply (disarmed,
  // or any command other than 0x28/0x2C/0x31/0x32/0x36/0x3C), so running it first matters only for
  // frames that both this call and the is_exchange_internal_command() check below would take,
  // i.e. only 0x3C/0x3D (that predicate's entire domain, decisions_exchange.h).
  if (this->key_extraction_.try_handle_frame(frame, packet.freq_hz))
    return;

  // Exchange-internal frames (0x3C challenge request, 0x3D challenge response) belonging to
  // *another* controller's authenticated exchange carry no extractable status data for a passive
  // observer — skip silently. They remain visible in io_capture (stage=parse_ok).
  // A registered device's challenge to another controller may still warrant a poll of our own
  // (note_foreign_challenge_()); its content is never applied.
  if (decisions::is_exchange_internal_command(frame.cmd)) {
    this->note_foreign_challenge_(frame);
    return;
  }

  if ((frame.ctrl0 & CTRL0_PROTOCOL_1W) != 0) {
    this->handle_oneway_frame_(frame, millis(), this->radio_->get_last_capture().rssi_or_unknown());
    return;
  }

  // A request overheard on air: name its sender, so a user can press a button on a controller and read its node ID
  // for the pull_key action (ADR 0130). Each source at most once per HeardSourceLog::INTERVAL_MS.
  this->log_heard_controller_(frame);

  // Limitation reads between other parties (a KLF 200 polling a window) are only rendered, so a
  // passive monitor's log shows what they asked and answered. Nothing is applied -- the sender's
  // key is unproven (ADR 0022) -- and the frame continues into the normal handling below.
  log_overheard_limitation_read(frame);

  if (frame.cmd == CMD_STATUS_UPDATE && memcmp(frame.dst, this->node_id_, NODE_ID_SIZE) == 0) {
    if (this->authenticate_request_(frame, packet.freq_hz)) {
      IoFrame resp;
      if (!create_status_update_resp(resp, this->node_id_, frame.src)) {
        detail::log_frame_issue(this, this->node_id_, "rx", "ack_build_failed", frame, packet.len);
        return;
      }
      // Device-originated updates may arrive while the sender and receiver are not aligned on the
      // same hop channel anymore. Broadcasting the ACK across all three IO-homecontrol channels
      // matched the behavior of real controllers and made updates reliable in practice. The channel
      // the exchange ran on goes first: the device is listening there, and in #163 a motor whose
      // exchange ran on CH3 got its acknowledgement last and re-sent its challenge answer once.
      const uint16_t ack_preamble = this->radio_->response_preamble();
      const auto ack_order = decisions::status_update_ack_channel_order(packet.freq_hz);
      this->transmit_frame_(resp, ack_order[0], ack_preamble);
      this->transmit_frame_(resp, ack_order[1], ack_preamble);
      this->transmit_frame_(resp, ack_order[2], ack_preamble);
      this->update_device_status_(frame);
    } else {
      detail::log_frame_issue(this, this->node_id_, "rx", "auth_failed", frame, packet.len);
    }
    return;
  }

  // A device event report from a registered device is recorded whoever it is addressed to, before
  // anything below can treat it as someone else's traffic (a 0x71 to another controller, a 0x70 for
  // act_on_overheard_request_()). Recording only: nothing is transmitted, no state is touched.
  if (this->record_if_device_event_(frame, /*reached_unhandled_fallback=*/false))
    return;

  if (frame.cmd == CMD_PRIVATE_RESP || frame.cmd == CMD_STATUS_UPDATE) {
    // Passive receive mode can still observe replies/status from other exchanges (another
    // controller sharing a device, or an attacker who knows the device's node ID -- node IDs
    // travel in the clear, see README.md's "Reporting Unsupported Devices"). Nothing here proves
    // the frame's source currently holds the system key, so its content is never applied -- see
    // ADR 0022. Only the sender's link health is stamped (ADR 0131); state stays as it is until this hub's
    // own next authenticated poll corrects it.
    this->handle_overheard_status_(frame, packet.len);
    return;
  }

  // A device telling the hub's own node id that a register changed (ADR 0151): a hint for a read, never applied.
  if (this->read_after_pushed_register_write_(frame))
    return;

  // A frame of another controller to one of our registered devices, or from a linked 2W
  // controller: act_on_overheard_request_() decides whether it warrants a poll of our own.
  if (this->act_on_overheard_request_(frame))
    return;

  detail::log_frame_issue(this, this->node_id_, "rx", "unhandled_cmd", frame, packet.len);

  this->record_if_device_event_(frame, /*reached_unhandled_fallback=*/true);

  // If the command is not in our known set AND the frame was addressed to our hub, it may be a
  // protocol extension we should support — ask the user to report it. Frames merely overheard
  // between other devices (not addressed to us) are still logged above at debug level, but do
  // not warrant a warning: we are not a party to that exchange, so there is nothing to add.
  const bool addressed_to_us = memcmp(frame.dst, this->node_id_, NODE_ID_SIZE) == 0;
  if (addressed_to_us && std::strcmp(command_name(frame.cmd), "UNKNOWN_CMD") == 0) {
    const std::string src_id = node_id_to_string(frame.src);
    ESP_LOGW(detail::TAG,
             "Received unknown command 0x%02X from %s. "
             "If you see this repeatedly, please file a GitHub issue with this command ID, "
             "your device model, and the log context so protocol support can be extended.",
             frame.cmd, src_id.c_str());
  }
}

}  // namespace home_io_control
}  // namespace esphome
