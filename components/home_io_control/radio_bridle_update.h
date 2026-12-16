/// @file
/// @brief The rules of a firmware update over a Bridle link, as pure functions.
/// @ingroup hioc_radio
///
/// RadioBridle (radio_bridle.h) runs the update (spec §3.3, §8.7); every question it asks along the way is answered
/// here, without a stream, a clock or a co-processor: where the update starts, whether an image fits the board and the
/// protocol, how long a reply is waited for, and what the answer to each step means. Tested in
/// tests/radio/radio_bridle_update_test.cpp. Compiled only under `IOHOME_BRIDLE`.

#pragma once

// IOHOME_BRIDLE is only visible after something pulls in esphome/core/defines.h (ESPHome codegen's
// cg.add_define() lands there, not as a compiler -D flag): this include must run before the #ifdef,
// or the file silently compiles to nothing in a real build although the host tests (which pass
// -DIOHOME_BRIDLE) are fine.
#include "esphome/core/hal.h"

#ifdef IOHOME_BRIDLE

#include <cstdint>
#include <cstring>

#include "radio_bridle_codec.h"

namespace esphome::home_io_control::bridle {

// === Timing and retries ===

/// Time a host adds to a loader's `max_reply_ms` before it calls a reply lost: the link's transit and the hub's own
/// latency, which the loader's limit (measured from the command's last byte) does not include.
static constexpr uint32_t UPDATE_REPLY_MARGIN_MS = 250;
/// How long the boot `ready` of a loader or of the new application may take after the `ack` that announced it before
/// the host asks with `hello`, and the time between two such `hello`s: the 2 s of the boot sequence (spec §8.1, §3.3).
static constexpr uint32_t UPDATE_BOOT_READY_MS = 2000;
/// How long the host waits in all for the `ready` of a loader or of the new application, the `hello`s that follow
/// UPDATE_BOOT_READY_MS included: a `hello` at 2, 4 and 6 s, then 2 s for the last one's answer. A `ready` that does
/// not come by then is a co-processor that does not answer.
static constexpr uint32_t UPDATE_READY_LIMIT_MS = 4 * UPDATE_BOOT_READY_MS;
/// Times one command is sent again after its reply did not come. A lost reply is rare on a wire a few centimetres
/// long; a command that three more sends did not get answered means the link or the loader is gone.
static constexpr uint8_t UPDATE_RESEND_LIMIT = 3;

/// How long a reply of a loader that states @p max_reply_ms is waited for.
[[nodiscard]] constexpr uint32_t update_reply_wait_ms(uint16_t max_reply_ms) {
  return static_cast<uint32_t>(max_reply_ms) + UPDATE_REPLY_MARGIN_MS;
}

// === Where the update starts ===

/// What the co-processor currently is, as far as an update is concerned.
enum class UpdateStart : uint8_t {
  ENTER_LOADER,      ///< An application that sends `enter_loader` and whose loader serves this link.
  TRY_ENTER_LOADER,  ///< An application whose protocol version the host refuses: `enter_loader` is frozen (spec §10.3),
                     ///< its caps and `loader_link` are not, so the host sends it and lets the answer say.
  ALREADY_IN_LOADER,  ///< A loader: the update starts at `fw_begin`.
  NOT_UPDATABLE,      ///< An application with no loader, or one whose loader does not serve this link.
};

/// @brief Where an update starts.
/// @param in_loader The last `ready` was a loader's.
/// @param version_refused The application's protocol version is one the host refuses; nothing else of its `ready` was
/// read.
/// @param has_loader_entry The application's device caps include `loader_entry`.
/// @param loader_link The application's `ready` says its loader serves this link (info `loader_link` 1). A host
///        sends `enter_loader` only after a `ready` of its own link said so (spec §3.3), so an absent value is 0.
[[nodiscard]] constexpr UpdateStart update_start(bool in_loader, bool version_refused, bool has_loader_entry,
                                                 bool loader_link) {
  if (in_loader)
    return UpdateStart::ALREADY_IN_LOADER;
  if (version_refused)
    return UpdateStart::TRY_ENTER_LOADER;
  return has_loader_entry && loader_link ? UpdateStart::ENTER_LOADER : UpdateStart::NOT_UPDATABLE;
}

/// Whether an application's error answer to `enter_loader` says it has no loader for this link: `unknown_type` (a Kite
/// older than the loader) and `unsupported` (a loader that does not serve this link) are both frozen (spec §3.3,
/// §10.3).
[[nodiscard]] constexpr bool means_no_loader(ErrorCode code) {
  return code == ErrorCode::UNKNOWN_TYPE || code == ErrorCode::UNSUPPORTED;
}

// === The image against the board ===

/// What the check of an image against the radio found.
enum class ImageCheck : uint8_t {
  OK,                    ///< The loader will take it and the host will talk to the application afterwards.
  WRONG_BOARD,           ///< The image's `board` is not the radio's (compared byte for byte, spec §3.3).
  PROTOCOL_NOT_ACCEPTED  ///< The application in the image reports a protocol version the host refuses.
};

/// @brief Whether an image may be sent to the radio.
///
/// The loader repeats the board check, but a host that skips its own learns of a wrong board only after it
/// has made the radio's application invalid (`fw_begin`). The protocol check protects the host: an application it would
/// refuse at its next handshake leaves a radio the hub cannot use, and while the protocol is 0.y it can only be put
/// right from a loader the hub no longer reaches.
/// @param header The image's header.
/// @param radio_board The board the radio states, empty when it states none (an application need not).
[[nodiscard]] inline ImageCheck check_image(const ImageHeader &header, const char *radio_board) {
  if (radio_board != nullptr && radio_board[0] != '\0' && std::strcmp(header.board, radio_board) != 0)
    return ImageCheck::WRONG_BOARD;
  if (!version_accepted(PROTO_MAJOR, PROTO_MINOR, header.app_proto_major, header.app_proto_minor))
    return ImageCheck::PROTOCOL_NOT_ACCEPTED;
  return ImageCheck::OK;
}

// === What the answer to a step means ===

/// The three kinds of command an update sends.
enum class UpdateStep : uint8_t {
  BEGIN,  ///< `fw_begin`
  DATA,   ///< `fw_data`
  END,    ///< `fw_end`
};

/// What the host got for a command of the update.
enum class StepReply : uint8_t {
  ACK,
  ERROR,
  NO_REPLY,  ///< Nothing within the loader's own limit plus the margin.
};

/// What the host does next.
enum class StepAction : uint8_t {
  NEXT,            ///< The step is done: go on with the next one.
  RESEND,          ///< Send the same command again (a lost reply; the loader answers a repeat harmlessly, spec §3.3).
  LOOK_FOR_START,  ///< `fw_end` got no reply: its `ack` and the application's boot `ready` may both be lost, so ask
                   ///< with `hello` which of the two the radio is in.
  FAIL_REFUSED,    ///< The loader refused the command: `wrong_board`, `bad_image`, `flash_fail` or any other `error`.
  FAIL_OUT_OF_ORDER,  ///< `out_of_order`: the loader is not where this host thinks it is (it was reset, or another
                      ///< host took it). The host does not resume (spec §3.3): the update is over.
  FAIL_BAD_HASH,      ///< `bad_hash` at `fw_end`: the stored application is invalid and the update is over.
  FAIL_NO_REPLY,      ///< The command went unanswered through every resend.
};

/// @brief The meaning of the answer to one command of the update.
/// @param step Which command it was.
/// @param reply What came back.
/// @param code The error code when @p reply is ERROR.
/// @param resends Times this command has been sent again already.
[[nodiscard]] constexpr StepAction classify_step_reply(UpdateStep step, StepReply reply, ErrorCode code,
                                                       uint8_t resends) {
  switch (reply) {
    case StepReply::ACK:
      return StepAction::NEXT;
    case StepReply::NO_REPLY:
      if (step == UpdateStep::END)
        return StepAction::LOOK_FOR_START;
      return resends < UPDATE_RESEND_LIMIT ? StepAction::RESEND : StepAction::FAIL_NO_REPLY;
    case StepReply::ERROR:
      switch (code) {
        case ErrorCode::OUT_OF_ORDER:
          return StepAction::FAIL_OUT_OF_ORDER;
        case ErrorCode::BAD_HASH:
          return StepAction::FAIL_BAD_HASH;
        default:
          return StepAction::FAIL_REFUSED;
      }
  }
  return StepAction::FAIL_REFUSED;
}

// === Chunks ===

/// Bytes of the next `fw_data`: a full chunk, or what is left.
/// @param offset Bytes sent so far.
/// @param total Bytes of the application.
[[nodiscard]] constexpr size_t next_chunk_bytes(uint32_t offset, uint32_t total) {
  size_t const left = total > offset ? total - offset : 0;
  return left < FW_DATA_MAX_BYTES ? left : FW_DATA_MAX_BYTES;
}

}  // namespace esphome::home_io_control::bridle

#endif  // IOHOME_BRIDLE
