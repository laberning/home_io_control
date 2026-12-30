#pragma once

/// @file transfer_write_session.h
/// @brief One write of a device's data-object entry over the data transport, as a pure request/answer state machine.
/// @ingroup hioc_hub
///
/// A TransferWriteSession walks the three requests of one write (ADR 0152): the write open that names the entry and the
/// length of the value, the one data block that carries the value, and the close. Like TransferSession for a read, it
/// sends nothing and waits for nothing: a runner asks it for the next request, performs the exchange its own way and
/// hands the answer back, so the order of requests and the meaning of each answer exist once. Once the device accepted
/// the open, the session's last request is always the close, whatever went wrong in between; an open the device did not
/// accept needs none.
///
/// A request is built only for an entry of the write table (create_transfer_write_open(),
/// create_transfer_write_block()), and the value is judged by the entry's form before the first request goes out, so a
/// value the entry refuses sends nothing. The session includes no hub header and no radio header: it is tested with
/// answers written by hand.

#include "proto_codecs.h"
#include "proto_constants.h"
#include "proto_frame.h"
#include "device_transfer_tables.h"

#include <cstdint>
#include <optional>
#include <span>

namespace esphome {
namespace home_io_control {

/// @brief How a transfer write ended.
enum class TransferWriteOutcome : uint8_t {
  WRITTEN,    ///< The device acknowledged the data block.
  REFUSED,    ///< The hub itself refused to write: an entry outside the write table or a value the entry's form
              ///< does not take. Nothing was sent.
  DECLINED,   ///< The device answered the open, but did not accept it: another status (4 for an entry it computes
              ///< itself), another length than the entry's, or an answer that is no open answer.
  NO_ANSWER,  ///< The device never answered the open.
  NOT_ACKNOWLEDGED,  ///< The open was accepted and the data block was not acknowledged: the value went out and the
                     ///< device may or may not have taken it.
};

/// @brief Short lower-case name of an outcome, for logs.
/// @param outcome Outcome to name.
[[nodiscard]] const char *transfer_write_outcome_name(TransferWriteOutcome outcome);

/// @brief The state of one write of one entry.
///
/// Usage: build, then repeat `next_request()`, perform the exchange, `on_answer()` until `done()`. A runner spaces the
/// requests TRANSFER_STEP_GAP_MS apart (proto_timing.h), none before the first.
/// @ingroup hioc_hub
class TransferWriteSession {
 public:
  /// @param entry The entry to write; the session refuses one that is not in @p allowlist.
  /// @param value The value in the entry's natural units; the session refuses one the entry's form does not take.
  /// @param allowlist What the builders accept. Production code leaves the default, TRANSFER_WRITE_ENTRIES.
  TransferWriteSession(const TransferWriteEntry &entry, float value,
                       std::span<const TransferWriteEntry> allowlist = TRANSFER_WRITE_ENTRIES)
      : entry_(entry), value_(value), allowlist_(allowlist) {}

  /// @brief Build the next request of the write.
  ///
  /// Call again only after on_answer() for the previous request.
  /// @param own Controller's 3-byte node ID.
  /// @param dst Target device's 3-byte node ID.
  /// @param low_power True if the target is a low-power device (sets CTRL1_LOW_POWER).
  /// @param[out] request The request to send.
  /// @return true when @p request holds a request to send; false when the write is over (done()), also when the entry
  ///         or the value is refused, which ends it as REFUSED without sending anything.
  bool next_request(const uint8_t *own, const uint8_t *dst, bool low_power, IoFrame &request);

  /// @brief Take the device's answer to the request next_request() just built.
  /// @param reply The answer, or nullptr when the device did not answer. The answer to the close is ignored.
  void on_answer(const IoFrame *reply);

  /// True once the write ended and no request is left; outcome() is final.
  [[nodiscard]] bool done() const { return phase_ == Phase::DONE; }
  /// How the write ended; meaningful once done().
  [[nodiscard]] TransferWriteOutcome outcome() const { return outcome_; }
  /// The last well-formed open answer (handle, status, length); all zero until the device answered the open.
  [[nodiscard]] const TransferOpenReply &open() const { return open_; }
  /// The result byte of the error reply (CMD_ERROR_RESP) the device gave to the open or the data block; none when it
  /// gave none. Names why the write failed: command_result_name().
  [[nodiscard]] std::optional<uint8_t> error_result() const { return error_result_; }

 private:
  /// Where the write stands.
  enum class Phase : uint8_t {
    OPEN,   ///< The open is next.
    BLOCK,  ///< The device accepted the open; the data block is next.
    CLOSE,  ///< The close is next; the outcome is already decided.
    DONE,   ///< Nothing is left to send.
  };

  /// Keep the result byte of an error reply.
  void note_error_reply_(const IoFrame *reply);
  void on_open_answer_(const IoFrame *reply);
  void on_block_answer_(const IoFrame *reply);
  /// The transfer is open at the device: the next request is the close, and the write ends as @p outcome.
  void close_then_(TransferWriteOutcome outcome);
  void finish_(TransferWriteOutcome outcome);

  TransferWriteEntry entry_;
  float value_;
  std::span<const TransferWriteEntry> allowlist_;
  Phase phase_{Phase::OPEN};
  TransferOpenReply open_{};
  std::optional<uint8_t> error_result_;
  TransferWriteOutcome outcome_{TransferWriteOutcome::NO_ANSWER};  ///< Final once done(); the pending one in CLOSE.
};

}  // namespace home_io_control
}  // namespace esphome
