/// @file
/// @brief RadioBridle: the loader mode and the firmware update (spec §3.3, §8.7).
/// @ingroup hioc_radio

// IOHOME_BRIDLE is only visible after something pulls in esphome/core/defines.h (ESPHome codegen's
// cg.add_define() lands there, not as a compiler -D flag): this include must run before the #ifdef,
// or the file silently compiles to nothing in a real build although the host tests (which pass
// -DIOHOME_BRIDLE) are fine.
#include "esphome/core/hal.h"

#ifdef IOHOME_BRIDLE

#include "radio_bridle.h"

#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::home_io_control {

static const char *const TAG = "home_io_control.bridle";

using namespace bridle;

namespace {

/// Copies the terminated text @p from into @p out (cut to @p cap, always terminated).
void copy_cstr(char *out, size_t cap, const char *from) { std::snprintf(out, cap, "%s", from); }

}  // namespace

// === What the co-processor says about its firmware ===

RadioFirmwareInfo RadioBridle::firmware_info() const {
  RadioFirmwareInfo info;
  if (this->in_loader_) {
    info.updatable = true;
    info.in_loader = true;
    info.firmware_valid = this->loader_.app_valid;
    copy_cstr(info.version, sizeof(info.version), this->loader_.app_fw_version);
    copy_cstr(info.board, sizeof(info.board), this->loader_.board);
    return info;
  }
  if (this->version_refused_) {
    info.updatable = true;  // enter_loader is frozen: the update tries it and learns whether a loader answers
    info.version_refused = true;
    return info;
  }
  if (this->link_ == Link::INIT)
    return info;  // nothing is known before the handshake
  copy_cstr(info.version, sizeof(info.version), this->fw_version_);
  copy_cstr(info.board, sizeof(info.board), this->board_);
  info.updatable = this->link_ == Link::RUNNING &&
                   update_start(false, false, this->has_loader_entry_, this->loader_link_) == UpdateStart::ENTER_LOADER;
  return info;
}

// === The update ===

FirmwareUpdateResult RadioBridle::update_firmware(const uint8_t *image, size_t size) {
  FirmwareUpdateResult result;
  ImageHeader header;
  ImageHeaderStatus const parsed = read_image_header(image, size, header);
  if (parsed != ImageHeaderStatus::OK) {
    ESP_LOGE(TAG, "firmware update: the image is refused: %s", image_header_status_name(parsed));
    result.status = FirmwareUpdateStatus::IMAGE_REFUSED;
    return result;
  }
  result.bytes_total = header.body_bytes;
  bool const link_reaches_it = this->link_ == Link::RUNNING || this->link_ == Link::LOADER;
  if (!link_reaches_it || update_start(this->in_loader_, this->version_refused_, this->has_loader_entry_,
                                       this->loader_link_) == UpdateStart::NOT_UPDATABLE) {
    ESP_LOGE(TAG,
             "firmware update: the co-processor cannot be updated over this link (it has no loader that serves it, "
             "or the link is not up)");
    result.status = FirmwareUpdateStatus::NOT_UPDATABLE;
    return result;
  }
  switch (check_image(header, this->in_loader_ ? this->loader_.board : this->board_)) {
    case ImageCheck::OK:
      break;
    case ImageCheck::WRONG_BOARD:
      ESP_LOGE(TAG, "firmware update: the image is for board %s, the co-processor is %s", header.board,
               this->in_loader_ ? this->loader_.board : this->board_);
      result.status = FirmwareUpdateStatus::IMAGE_REFUSED;
      return result;
    case ImageCheck::PROTOCOL_NOT_ACCEPTED:
      ESP_LOGE(TAG, "firmware update: the image's firmware speaks Bridle %u.%u, this firmware %u.%u would refuse it",
               header.app_proto_major, header.app_proto_minor, PROTO_MAJOR, PROTO_MINOR);
      result.status = FirmwareUpdateStatus::IMAGE_REFUSED;
      return result;
  }

  this->update_running_ = true;
  result.status = this->run_update_(header, image + IMAGE_HEADER_BYTES, result);
  this->update_running_ = false;
  if (result.done()) {
    ESP_LOGI(TAG, "firmware update: done, the co-processor runs %s (%" PRIu32 " bytes, %" PRIu32 " resends)",
             this->fw_version_, result.bytes_sent, result.resends);
  } else {
    ESP_LOGE(TAG, "firmware update: %s after %" PRIu32 " of %" PRIu32 " bytes; %s",
             firmware_update_status_name(result.status), result.bytes_sent, result.bytes_total,
             this->in_loader_ ? "the co-processor stays in its loader, and the update can be started again"
                              : "the co-processor runs its firmware");
  }
  return result;
}

FirmwareUpdateStatus RadioBridle::run_update_(const ImageHeader &header, const uint8_t *body,
                                              FirmwareUpdateResult &result) {
  if (!this->in_loader_) {
    FirmwareUpdateStatus const entered = this->enter_loader_();
    if (entered != FirmwareUpdateStatus::DONE)
      return entered;
  }
  // A loader always states its board, and the image must name it (spec §3.3): the check an application that does not
  // state one skipped above.
  if (check_image(header, this->loader_.board) == ImageCheck::WRONG_BOARD) {
    ESP_LOGE(TAG, "firmware update: the image is for board %s, the loader is board %s", header.board,
             this->loader_.board);
    return FirmwareUpdateStatus::IMAGE_REFUSED;
  }
  FwBegin begin;
  begin.header = header;
  if (this->run_update_step_(begin, UpdateStep::BEGIN, result.resends) != StepAction::NEXT)
    return FirmwareUpdateStatus::BEGIN_FAILED;
  // The loader has made the stored application invalid by taking `fw_begin` (spec §3.3): what a failure from here on
  // leaves is a loader with no firmware.
  this->loader_.app_valid = false;
  this->loader_.app_fw_version[0] = '\0';
  this->notify_state_changed_();  // firmware_info() now says the stored firmware is gone
  uint32_t offset = 0;
  while (offset < header.body_bytes) {
    size_t const n = next_chunk_bytes(offset, header.body_bytes);
    FwData chunk;
    chunk.offset = offset;
    chunk.data = {body + offset, n};
    if (this->run_update_step_(chunk, UpdateStep::DATA, result.resends) != StepAction::NEXT)
      return FirmwareUpdateStatus::TRANSFER_FAILED;
    offset += static_cast<uint32_t>(n);
    result.bytes_sent = offset;
  }
  switch (this->run_update_step_(FwEnd{}, UpdateStep::END, result.resends)) {
    case StepAction::NEXT:
      return this->start_new_application_(false);
    case StepAction::LOOK_FOR_START:
      return this->start_new_application_(true);
    case StepAction::FAIL_BAD_HASH:
    case StepAction::FAIL_REFUSED:
      return FirmwareUpdateStatus::VERIFY_FAILED;
    default:
      return FirmwareUpdateStatus::TRANSFER_FAILED;
  }
}

bool RadioBridle::await_boot_ready_(uint32_t quiet_ms, uint32_t limit_ms, Message &out) {
  uint32_t const start = millis();
  uint32_t hello_at_ms = quiet_ms;  // elapsed time of the next `hello`
  bool hello_open = false;          // a `hello` is sent and its reply (a `ready`, or an `error`) is awaited
  this->awaiting_ = false;
  // The wait follows a reboot, which restarts the message counter at the boot `ready`. When that `ready` is lost, the
  // first message heard is a later count of the new firmware, not a gap in the old one's stream.
  this->expected_counter_known_ = false;
  while (true) {
    this->drain_();
    if (hello_open && this->await_done_) {
      if (this->reply_[0] == static_cast<uint8_t>(MsgType::READY)) {
        std::memcpy(this->ready_msg_, this->reply_, this->reply_len_);
        this->ready_msg_len_ = this->reply_len_;
        this->ready_pending_ = true;
      }
      hello_open = false;  // an `error` answers a `hello` the wait does not need: the next one tries again
      this->awaiting_ = false;
    }
    if (this->ready_pending_ || this->wait_expired_(start, limit_ms))
      break;
    if (millis() - start >= hello_at_ms) {
      uint8_t const seq = this->send_command_(Hello{});
      hello_at_ms += UPDATE_BOOT_READY_MS;
      hello_open = seq != 0;
      this->awaiting_ = hello_open;  // the `ready` that answers it is a reply to this command (route_reply_)
      this->await_seq_ = seq;
      this->await_type_ = MsgType::READY;
      this->await_done_ = false;
      this->await_errored_ = false;
    }
    App.feed_wdt();
  }
  this->awaiting_ = false;
  if (!this->ready_pending_)
    return false;
  this->ready_pending_ = false;
  this->expected_counter_known_ = true;  // the `ready` set the next count (note_event_counter_())
  return decode_message(this->ready_msg_, this->ready_msg_len_, out) == DecodeStatus::OK &&
         std::holds_alternative<Ready>(out.body);
}

FirmwareUpdateStatus RadioBridle::enter_loader_() {
  // What the application had in flight dies with it: no answer to an unawaited command will come.
  this->pending_count_ = 0;
  this->hb_pending_ = false;
  this->ready_pending_ = false;
  uint8_t const seq = this->send_command_(EnterLoader{});
  Wait const waited = this->await_(seq, MsgType::ACK, ACK_TIMEOUT_MS);
  if (waited == Wait::ERROR) {
    // A refusal reboots nothing (spec §2.2): the application runs on. `unsupported` is the loader that does not
    // serve this link, which the `ready` said already.
    ESP_LOGE(TAG, "firmware update: the co-processor refused enter_loader (error %u, detail %u)",
             static_cast<unsigned>(this->last_error_code_), static_cast<unsigned>(this->last_error_detail_));
    return means_no_loader(this->last_error_code_) ? FirmwareUpdateStatus::NO_LOADER
                                                   : FirmwareUpdateStatus::ENTER_FAILED;
  }
  // The `ack` came, or was lost on a co-processor that rebooted all the same: the loader's boot `ready` says which.
  Message m;
  if (!this->await_boot_ready_(UPDATE_BOOT_READY_MS, UPDATE_READY_LIMIT_MS, m) ||
      !std::get<Ready>(m.body).is_loader()) {
    ESP_LOGE(TAG, "firmware update: no loader answered after enter_loader (%s)",
             waited == Wait::REPLIED ? "acknowledged" : "not acknowledged");
    // A co-processor that acknowledged has rebooted into something: configure it again like after any reboot.
    if (waited == Wait::REPLIED && !this->version_refused_)
      this->begin_resync_("no loader ready after enter_loader", false);
    return FirmwareUpdateStatus::ENTER_FAILED;
  }
  return this->accept_loader_ready_(std::get<Ready>(m.body), false) ? FirmwareUpdateStatus::DONE
                                                                    : FirmwareUpdateStatus::ENTER_FAILED;
}

StepAction RadioBridle::run_update_step_(const Body &body, UpdateStep step, uint32_t &resends) {
  uint32_t const wait_ms = update_reply_wait_ms(this->loader_.max_reply_ms);
  for (uint8_t sent_again = 0;; sent_again++) {
    uint8_t const seq = this->send_command_(body);
    Wait const waited = seq == 0 ? Wait::ERROR : this->await_(seq, MsgType::ACK, wait_ms);
    if (seq == 0)
      this->last_error_code_ = ErrorCode::MALFORMED;  // the command did not fit a message: nothing was sent
    StepReply reply = StepReply::NO_REPLY;
    if (waited == Wait::REPLIED) {
      reply = StepReply::ACK;
    } else if (waited == Wait::ERROR) {
      reply = StepReply::ERROR;
    }
    StepAction const action = classify_step_reply(step, reply, this->last_error_code_, sent_again);
    if (action == StepAction::RESEND) {
      resends++;
      continue;
    }
    if (reply == StepReply::ERROR) {
      ESP_LOGE(TAG, "firmware update: the loader answered error %u (detail %u) to command 0x%02X",
               static_cast<unsigned>(this->last_error_code_), static_cast<unsigned>(this->last_error_detail_),
               static_cast<unsigned>(msg_type_of(body)));
    } else if (reply == StepReply::NO_REPLY) {
      ESP_LOGE(TAG, "firmware update: no reply to command 0x%02X within %" PRIu32 " ms",
               static_cast<unsigned>(msg_type_of(body)), wait_ms);
    }
    return action;
  }
}

FirmwareUpdateStatus RadioBridle::start_new_application_(bool reply_lost) {
  Message m;
  // The application's boot `ready` is the answer to `fw_end` whether or not its `ack` was seen, and the one thing a
  // host can lose: the wait asks with `hello`, which the loader and the application answer alike (spec §3.3, §8.1).
  // When the `ack` did not come either, the host does not stay quiet before the first one.
  bool const got = this->await_boot_ready_(reply_lost ? 0 : UPDATE_BOOT_READY_MS, UPDATE_READY_LIMIT_MS, m);
  if (!got) {
    ESP_LOGE(TAG, "firmware update: neither the new firmware nor the loader answers");
    return FirmwareUpdateStatus::START_FAILED;
  }
  const Ready *ready = std::get_if<Ready>(&m.body);  // await_boot_ready_() only returns a `ready`
  if (ready->is_loader()) {
    // The loader did not start the application: after a lost `ack` of fw_end that is a hash it did not accept.
    this->accept_loader_ready_(*ready, false);
    ESP_LOGE(TAG, "firmware update: the co-processor is still in its loader, %s",
             this->loader_.app_valid ? "which holds a valid firmware" : "which holds no valid firmware");
    return reply_lost && !this->loader_.app_valid ? FirmwareUpdateStatus::VERIFY_FAILED
                                                  : FirmwareUpdateStatus::START_FAILED;
  }
  // The application is back; from here it is the start-up of the driver again: accept the `ready`, configure.
  if (!this->accept_ready_(*ready, false) || !this->configure_()) {
    ESP_LOGE(TAG, "firmware update: the new firmware runs but could not be configured; the link is down");
    this->next_retry_ms_ = millis() + DOWN_RETRY_MS;
    this->set_link_(Link::DOWN, "the new firmware was not acceptable");
    return FirmwareUpdateStatus::START_FAILED;
  }
  this->finish_resync_();  // the link runs, idle and with nothing pending
  this->last_command_sent_ms_ = millis();
  return FirmwareUpdateStatus::DONE;
}

}  // namespace esphome::home_io_control

#endif  // IOHOME_BRIDLE
