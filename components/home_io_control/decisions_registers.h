#pragma once

/// @file decisions_registers.h
/// @brief Pure rules on a heater's register answers: a repeat of the previous answer, and an acknowledgement that does
/// not carry the value written.
/// @ingroup hioc_hub
///
/// Some heaters answer a read of a register they do not hold with the value bytes of the register read just before
/// it, instead of with none. The copy has the header of the register asked for and all value bytes of the previous
/// reply, length included, so no check on the value alone sees it. The rules here decide from the bytes of three
/// replies; the controller keeps the replies and runs the control read (ADR 0104).
///
/// Evidence: two Atlantic Adelis towel dryer captures (register 0x0110 answers the eight clock bytes of the 0x010F
/// read before it, seconds later and in two sweeps) and a Thermor Symphonik report, where two registers answered with
/// the bytes of the register read before them while a third register answered its own value straight after the same
/// read. Other absent registers answer without any value, which the controller handles on its own.
///
/// Inline and stateless, testable without radio hardware or timing.

#include "proto_constants.h"
#include "proto_frame.h"
#include "proto_private_registers.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace esphome {
namespace home_io_control {
namespace decisions {

// == Repeated register answers ==

/// Whether a register answer is worth a control read.
enum class RegisterAnswerKind : uint8_t {
  DISTINCT,  ///< The bytes differ from the reply before them: they cannot be a copy, so they are the register's own.
  SAME,      ///< The bytes equal the reply before them: a copy or a real value that happens to be equal.
};

/// What a control read made of an answer that equalled the reply before it.
enum class ControlOutcome : uint8_t {
  REPEATED,   ///< The second answer followed the control read: the heater repeats its previous answer here.
  REAL,       ///< The second answer kept the first one's bytes although the control differed: a value of its own.
  UNSETTLED,  ///< The control read cannot tell (no usable control, a missed read, other bytes): decide nothing.
};

/// How well a proven register serves as the control of a suspect answer.
enum class ControlFit : uint8_t {
  NONE,          ///< No value, or the suspect answer's bytes: a copy and a real value would look alike.
  OTHER_BYTES,   ///< The suspect answer's length with other content: it separates the two, but a value that changes
                 ///< to the control's bytes between the two asks would pass for a copy.
  OTHER_LENGTH,  ///< Another length: a register answers its own value in its own length, so a second answer of the
                 ///< control's length can only be a copy.
};

/// Compare a register's answer with the heater's reply to the register read before it.
/// @param previous_reply Value bytes of the previous register reply of the device; empty when there is none.
/// @param answer Value bytes of the answer, not empty (an empty answer is a register the device does not hold).
/// @return SAME only when length and content are equal; with no previous reply there is nothing to copy.
inline RegisterAnswerKind classify_register_answer(std::span<const uint8_t> previous_reply,
                                                   std::span<const uint8_t> answer) {
  if (previous_reply.empty() || previous_reply.size() != answer.size())
    return RegisterAnswerKind::DISTINCT;
  for (size_t i = 0; i < answer.size(); i++) {
    if (previous_reply[i] != answer[i])
      return RegisterAnswerKind::DISTINCT;
  }
  return RegisterAnswerKind::SAME;
}

/// Rank a proven register as the control of a suspect answer. The controller takes a register of another length
/// where the heater has one, and one of other bytes only when it has none.
/// @param first Value bytes of the suspect answer, not empty.
/// @param candidate Value bytes the proven register answered last; empty when it has none.
/// @return The fit; see ControlFit.
inline ControlFit classify_control_fit(std::span<const uint8_t> first, std::span<const uint8_t> candidate) {
  if (candidate.empty() || classify_register_answer(first, candidate) == RegisterAnswerKind::SAME)
    return ControlFit::NONE;
  return candidate.size() != first.size() ? ControlFit::OTHER_LENGTH : ControlFit::OTHER_BYTES;
}

/// Settle a suspect answer with a control read: the register is asked again after a register the heater is known to
/// hold was read with other bytes. A heater that repeats its previous answer now repeats the control's bytes; one that
/// holds the register answers as before.
/// @param first Value bytes of the suspect answer.
/// @param control Value bytes of the control register's fresh read; empty when it was missed or came without a value.
/// @param second Value bytes of the register's second answer; empty when it was missed or came without a value.
/// @return REPEATED when the second answer equals the control, REAL when it equals the first answer, UNSETTLED when
///         the control is missing or equals the first answer (it separates nothing), the second answer is missing, or
///         it equals neither.
inline ControlOutcome classify_control_outcome(std::span<const uint8_t> first, std::span<const uint8_t> control,
                                               std::span<const uint8_t> second) {
  if (control.empty() || second.empty() || classify_register_answer(first, control) == RegisterAnswerKind::SAME)
    return ControlOutcome::UNSETTLED;
  if (classify_register_answer(control, second) == RegisterAnswerKind::SAME)
    return ControlOutcome::REPEATED;
  if (classify_register_answer(first, second) == RegisterAnswerKind::SAME)
    return ControlOutcome::REAL;
  return ControlOutcome::UNSETTLED;
}

// == Acknowledged writes ==

/// Whether a device that acknowledged a register write holds the value that was sent.
/// @details A device that takes a write usually echoes the new value bytes in its acknowledgement; one that keeps its
///          own value may acknowledge with those (a towel dryer acknowledged a write of its last-run duration registers
///          and kept the old duration, issue #202). Another value does not prove the write was dropped: a water heater
///          acknowledged its boost and away duration writes with `00` and took the values (issue #310). The
///          acknowledgement says only what the device answered: the register read back afterwards tells what it keeps.
/// @param sent Value bytes the request carried; empty for a read, which carries no value to compare.
/// @param acknowledged Value bytes of the acknowledgement.
/// @return true for a read, otherwise only when length and content are equal.
inline bool ack_kept_written_value(std::span<const uint8_t> sent, std::span<const uint8_t> acknowledged) {
  if (sent.empty())
    return true;
  return sent.size() == acknowledged.size() && std::equal(sent.begin(), sent.end(), acknowledged.begin());
}

// == Pushed register writes ==

/// A private-register write that a device sent to the hub's own node id, as `0C 61 <high> <low> <value...>`.
struct PushedRegisterWrite {
  uint8_t reg_hi = 0;              ///< High byte of the register number.
  uint8_t reg_lo = 0;              ///< Low byte of the register number.
  std::span<const uint8_t> value;  ///< The value bytes, for the log only; they point into the frame. May be empty.
};

/// Whether a frame is a device telling its controller, which is the hub's node id, that a register changed.
/// @details Some heaters send their change to the controller at once, as the write the hub itself sends to set a
///          register. Nothing proves the sender holds the system key, so the value is a hint to read the device and is
///          never applied (ADR 0151).
/// @param frame A received frame.
/// @param own The hub's node id.
/// @return The register and value of a two-way CMD_WRITE_PRIVATE addressed to `own` that carries a register-write
///         header; nothing for any other frame, including a read request and a short payload.
inline std::optional<PushedRegisterWrite> pushed_register_write(const IoFrame &frame, const uint8_t own[NODE_ID_SIZE]) {
  if ((frame.ctrl0 & CTRL0_PROTOCOL_1W) != 0 || frame.cmd != CMD_WRITE_PRIVATE ||
      memcmp(frame.dst, own, NODE_ID_SIZE) != 0 || frame.data_len < PRIVATE_REGISTER_HEADER_SIZE ||
      frame.data[0] != PRIVATE_REGISTER_PREFIX || frame.data[1] != PRIVATE_REGISTER_DIRECTION_SET)
    return std::nullopt;
  return PushedRegisterWrite{.reg_hi = frame.data[2],
                             .reg_lo = frame.data[3],
                             .value = std::span<const uint8_t>(frame.data + PRIVATE_REGISTER_VALUE_OFFSET,
                                                               frame.data_len - PRIVATE_REGISTER_VALUE_OFFSET)};
}

}  // namespace decisions
}  // namespace home_io_control
}  // namespace esphome
