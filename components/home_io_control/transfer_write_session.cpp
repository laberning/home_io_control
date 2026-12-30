/// @file transfer_write_session.cpp
/// @brief TransferWriteSession: the request and answer order of one write of a data-object entry, and what each answer
/// means.
/// @ingroup hioc_hub

#include "transfer_write_session.h"

#include "proto_commands.h"

namespace esphome {
namespace home_io_control {

const char *transfer_write_outcome_name(TransferWriteOutcome outcome) {
  switch (outcome) {
    case TransferWriteOutcome::WRITTEN:
      return "written";
    case TransferWriteOutcome::REFUSED:
      return "refused";
    case TransferWriteOutcome::DECLINED:
      return "declined";
    case TransferWriteOutcome::NO_ANSWER:
      return "no answer";
    case TransferWriteOutcome::NOT_ACKNOWLEDGED:
      return "not acknowledged";
  }
  return "unknown";
}

// === Requests ===

bool TransferWriteSession::next_request(const uint8_t *own, const uint8_t *dst, bool low_power, IoFrame &request) {
  switch (this->phase_) {
    case Phase::OPEN: {
      // The block is built once before the open: a value the entry's form refuses would otherwise be found only after
      // the device holds an open transfer. The handle is a stand-in, the frame is dropped.
      IoFrame probe;
      if (!create_transfer_write_block(probe, own, dst, 0, this->entry_, this->value_, low_power, this->allowlist_) ||
          !create_transfer_write_open(request, own, dst, this->entry_, low_power, this->allowlist_)) {
        this->finish_(TransferWriteOutcome::REFUSED);
        return false;
      }
      return true;
    }
    case Phase::BLOCK:
      if (create_transfer_write_block(request, own, dst, this->open_.handle, this->entry_, this->value_, low_power,
                                      this->allowlist_))
        return true;
      // Unreachable after the check at the open; the transfer is open, so it is closed.
      this->close_then_(TransferWriteOutcome::REFUSED);
      [[fallthrough]];
    case Phase::CLOSE:
      return create_transfer_read(request, own, dst, this->open_.handle, TRANSFER_CHUNK_CLOSE, low_power);
    case Phase::DONE:
      return false;
  }
  return false;
}

// === Answers ===

void TransferWriteSession::on_answer(const IoFrame *reply) {
  if (this->phase_ == Phase::OPEN || this->phase_ == Phase::BLOCK)
    this->note_error_reply_(reply);
  switch (this->phase_) {
    case Phase::OPEN:
      this->on_open_answer_(reply);
      break;
    case Phase::BLOCK:
      this->on_block_answer_(reply);
      break;
    case Phase::CLOSE:
      // The answer to the close is not checked: the write ends either way.
      this->finish_(this->outcome_);
      break;
    case Phase::DONE:
      break;
  }
}

void TransferWriteSession::note_error_reply_(const IoFrame *reply) {
  if (reply != nullptr && reply->cmd == CMD_ERROR_RESP && reply->data_len > 0)
    this->error_result_ = reply->data[0];
}

void TransferWriteSession::on_open_answer_(const IoFrame *reply) {
  if (reply == nullptr) {
    this->finish_(TransferWriteOutcome::NO_ANSWER);
    return;
  }
  TransferOpenReply answer;
  if (!decode_transfer_write_open_reply(*reply, answer)) {
    this->finish_(TransferWriteOutcome::DECLINED);
    return;
  }
  this->open_ = answer;
  if (!answer.ok()) {
    this->finish_(TransferWriteOutcome::DECLINED);
    return;
  }
  // The device accepted the open and holds a handle. It echoes the length it takes; another length than the entry's is
  // a device that does not mean this entry, so nothing is sent into it, and the handle is closed.
  if (answer.length != this->entry_.length) {
    this->close_then_(TransferWriteOutcome::DECLINED);
    return;
  }
  this->phase_ = Phase::BLOCK;
}

void TransferWriteSession::on_block_answer_(const IoFrame *reply) {
  // The acknowledgement echoes the handle and chunk and carries no data.
  const uint8_t *block = nullptr;
  uint8_t block_len = 0;
  const bool acknowledged = reply != nullptr &&
                            decode_transfer_block(*reply, this->open_.handle, TRANSFER_WRITE_CHUNK, block, block_len) &&
                            block_len == 0;
  this->close_then_(acknowledged ? TransferWriteOutcome::WRITTEN : TransferWriteOutcome::NOT_ACKNOWLEDGED);
}

// === Ending ===

void TransferWriteSession::close_then_(TransferWriteOutcome outcome) {
  this->outcome_ = outcome;
  this->phase_ = Phase::CLOSE;
}

void TransferWriteSession::finish_(TransferWriteOutcome outcome) {
  this->outcome_ = outcome;
  this->phase_ = Phase::DONE;
}

}  // namespace home_io_control
}  // namespace esphome
