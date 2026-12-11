#pragma once

/// @file decisions_oneway.h
/// @brief Pure rules for one-way (1W) remote frames: burst de-duplication, background-poll deferral, the
/// pairing-gesture shape, the state an assumed-state cover shows, the estimate of a one-way run, the command a
/// slider value becomes, the slat tilt a frame asks for and whether a typed frame is meant for another kind of device.
/// @ingroup hioc_hub
///
/// Inline, stateless helpers, testable without radio hardware or timing.

#include "proto_codecs.h"
#include "proto_constants.h"
#include "proto_device_kinds.h"
#include "device_model.h"
#include "oneway_controller.h"
#include "oneway_sequence_store.h"
#include "proto_frame.h"
#include "proto_main_parameters.h"
#include "proto_timing.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>

namespace esphome {
namespace home_io_control {
namespace decisions {

// == One-way (1W) remote frame handling ==

/// @brief What the hub does with the devices linked to a remote after one of that remote's 1W frames.
enum class LinkedRemoteFollow : uint8_t {
  READ,     ///< Follow the frame: poll the linked devices (ADR 0080).
  NOTHING,  ///< The frame is a known report that moves nothing; leave the linked devices alone.
};

/// @brief Decide whether a linked remote's 1W frame is followed by a read of the devices linked to it.
///
/// Unknown means read. A frame without a decoded command can still be a press: the Somfy My press is a
/// WRITE_PRIVATE without one and moves the cover (corpus capture somfy_smoove_oneway_favorite_sx1276). Only a frame the
/// decoder marked as a known report (OneWayReport) is left without a read, and only when it carries no command. A
/// new report row needs public evidence that the frame moves nothing.
/// @param info Decoded frame (see decode_1w_frame()).
/// @return NOTHING for a known report, READ for every other frame.
inline LinkedRemoteFollow follow_for_linked_remote_frame(const OneWayFrameInfo &info) {
  return !info.has_intent && info.report != OneWayReport::NONE ? LinkedRemoteFollow::NOTHING : LinkedRemoteFollow::READ;
}

/// @brief Whether a typed 1W frame (an "all awnings" broadcast, say) is meant for another kind of device.
/// @param info Decoded 1W frame info.
/// @param dev  Linked device; an unknown type on either side never mismatches.
/// @return true when both types are known and differ: the device is polled but not moved or stopped by it.
[[nodiscard]] inline bool frame_type_mismatches(const OneWayFrameInfo &info, const IoDevice &dev) {
  return info.target_type != DeviceType::UNKNOWN && dev.type != DeviceType::UNKNOWN && dev.type != info.target_type;
}

/// @brief Key fields of the last processed 1W frame, used to collapse a remote's repeat burst.
///
/// 1W remotes repeat each command 4×, a few milliseconds apart, for reliability, and a held button keeps
/// resending, so one logical press arrives as many identical frames. The key deliberately includes
/// the decoded intent bytes and not just the command byte: a move and a stop are *both*
/// CMD_EXECUTE and differ only in `main0`, so a command-only key silently discards a stop that
/// follows a move within the window — losing the sender event, the optimistic-target clear, and
/// the immediate poll that a stop is supposed to trigger.
///
/// For a frame with no decoded intent the destination is part of the key as well. A VELUX KLI's
/// Gear press sends its `0x2E` to several device classes a few hundred ms apart, and the classes it
/// names are the ones a new controller has to enroll on; keying on src+cmd alone would log only the
/// first of them.
/// Intent-bearing frames keep ignoring the destination: they fire sender events and optimistic
/// state, where one press must stay one press.
///
/// A decoded press usually also carries the sender's rolling sequence (see decode_1w_frame()), and every copy of one
/// press shares it while the next press counts up. Where both frames have it and go to the same destination, the
/// sequence tells a repeat from a new press exactly, so two quick presses of one button are two
/// presses. Across destinations the intent key above still decides: a sensor that sends one trigger
/// to several device classes gives each class frame its own sequence (corpus captures
/// wind_sensor_oneway_horizontal_awning_sx1276 and wind_sensor_oneway_unnamed_target_sx1276, one
/// burst of node 540B83), and that sweep is still one press.
struct OneWayDedupState {
  std::string src_id;           ///< Source node ID of the last processed frame; empty before the first.
  uint8_t cmd{0};               ///< Command byte.
  bool has_intent{false};       ///< Whether a command intent was decoded.
  uint8_t main0{0};             ///< First main byte — what distinguishes a move from a stop.
  uint8_t main1{0};             ///< Second main byte.
  uint32_t timestamp{0};        ///< millis() when the frame was processed.
  uint8_t dst[NODE_ID_SIZE]{};  ///< Destination address; compared for frames without intent and for the sequence rule.
  bool has_sequence{false};     ///< Whether the rolling sequence was decoded.
  uint16_t sequence{0};         ///< Rolling sequence; the same in every copy of one press.
};

/// Decide whether an incoming 1W frame repeats the previous one inside the burst window.
///
/// When both frames carry a rolling sequence and go to the same destination, they are the same press
/// exactly when the sequences are equal (and the frame is inside the window); a different sequence is
/// a new press however soon it comes. Any other pair is compared by the key described at
/// OneWayDedupState.
///
/// @param last     State recorded for the previously processed 1W frame.
/// @param incoming Candidate frame's key fields, with `timestamp` set to now.
/// @param window_ms Burst-suppression window.
/// @return true if the frame should be dropped as a repeat of `last`.
inline bool is_duplicate_1w_frame(const OneWayDedupState &last, const OneWayDedupState &incoming, uint32_t window_ms) {
  // `last.src_id` is empty until the first 1W frame is processed, so a real frame never matches it.
  if (last.src_id != incoming.src_id || last.cmd != incoming.cmd || last.has_intent != incoming.has_intent)
    return false;
  const bool same_dst = std::memcmp(last.dst, incoming.dst, NODE_ID_SIZE) == 0;
  if (last.has_sequence && incoming.has_sequence && same_dst) {
    if (last.sequence != incoming.sequence)
      return false;
    return (incoming.timestamp - last.timestamp) < window_ms;
  }
  if (incoming.has_intent && (last.main0 != incoming.main0 || last.main1 != incoming.main1))
    return false;
  if (!incoming.has_intent && !same_dst)
    return false;
  // Unsigned arithmetic makes this correct across the millis() wrap.
  return (incoming.timestamp - last.timestamp) < window_ms;
}

/// Whether the hub's wake-up setting is longer than a one-way identity's receiver was seen to obey.
///
/// True for an identity whose resolved wire profile is Somfy's (an unset manufacturer included, ADR 0119) that
/// sends the wake-up copy (`low_power: true`) when @p wake_ms is at least ONEWAY_WAKE_IGNORED_FROM_MS, the shortest
/// wake-up a Somfy one-way receiver was seen to ignore (ADR 0118). Advice only: the caller warns, nothing is
/// rejected or shortened. A VELUX identity never qualifies, and neither does an identity without the wake-up copy.
/// @param identity The one-way controller identity.
/// @param wake_ms  The `low_power_wake_ms` setting.
[[nodiscard]] inline bool wake_up_too_long_for(const OneWayControllerIdentity &identity, float wake_ms) {
  const OneWayWireProfile profile = resolve_oneway_wire_profile(identity.manufacturer);
  return profile.enroll_gesture == EnrollGesture::SOMFY && identity.power_class == OneWayPowerClass::LOW_POWER &&
         wake_ms >= ONEWAY_WAKE_IGNORED_FROM_MS;
}

/// Whether a frame an exchange wait ignored is kept for the one-way remote handling: only a 1W
/// frame, the handling's input. A two-way frame from a device outside the exchange stays ignored.
/// @param frame A parsed frame heard during an exchange wait.
[[nodiscard]] inline bool keep_overheard_frame_for_oneway_handling(const IoFrame &frame) {
  return (frame.ctrl0 & CTRL0_PROTOCOL_1W) != 0;
}

/// Decide whether to hold back a queued background poll because a 1W remote is still transmitting.
///
/// The radio is half-duplex and an authenticated exchange blocks for 1–3 s, during which no frame
/// can be received at all. A press on a linked remote schedules a status poll, so without this gate
/// the hub's own poll can start on top of the burst that triggered it and go deaf to the rest of it.
///
/// Only background polls are deferred. A user command must never wait on a remote the user may not
/// even own — 1W broadcasts carry no ownership marker, so the activity could be a neighbour's.
///
/// The hold re-arms on every 1W frame received while it is already active, so a real burst from one
/// remote (up to about 1.2 s with wake-up preambles, its copies well under `quiet_ms` apart) never gets
/// cut short mid-transmission. Left unchecked
/// that re-arming has no cap: sustained sub-`quiet_ms` 1W traffic from any source — including a
/// neighbour's, since these broadcasts carry no ownership marker — would hold background polls back
/// indefinitely. @p max_defer_ms bounds that: once that much time has passed since the burst
/// *started* (not the most recent frame), the poll is let through regardless of ongoing traffic.
/// The gate only ever delays a poll, never drops one — it stays queued and fires as soon as it is
/// no longer deferred.
///
/// @param next_op_is_background True if the queue front is a background poll (OperationQueue::is_background_op()).
/// @param first_1w_activity_ms  millis() of the first frame in the current 1W burst; 0 if none seen
///                               since boot.
/// @param last_1w_activity_ms   millis() of the most recent 1W frame; 0 if none seen since boot.
/// @param now                   Current millis().
/// @param quiet_ms              How long after 1W activity to hold background polls back.
/// @param max_defer_ms          Hard cap on total defer time, measured from first_1w_activity_ms.
/// @return true if the caller should skip dispatching this loop iteration.
inline bool defer_background_poll_for_1w_activity(bool next_op_is_background, uint32_t first_1w_activity_ms,
                                                  uint32_t last_1w_activity_ms, uint32_t now, uint32_t quiet_ms,
                                                  uint32_t max_defer_ms) {
  if (!next_op_is_background || last_1w_activity_ms == 0)
    return false;
  if (now - first_1w_activity_ms >= max_defer_ms)
    return false;
  return (now - last_1w_activity_ms) < quiet_ms;
}

/// True if a frame's shape matches a 1W remote's pairing gesture (issue #27/#65): CTRL0 1W bit
/// set, addressed to the 1W broadcast address (0x00003F), with one of the three command bytes
/// observed in the field capture — 0x20 (WRITE_PRIVATE), 0x39 (1W remove), or 0x2E (alternate
/// discovery, 1W-flagged). Shared between PairingAdvisor (classifying recorded telemetry events,
/// pairing_advisor.cpp) and the hub's normal passive RX path (hub_receive.cpp), which remembers a
/// recent sighting so a PROG press completed just before "Discover & Pair" is pressed isn't
/// invisible to the advisor purely because of when the discovery telemetry window happened to
/// open — see PairingTelemetry::record_recent_one_way_sighting().
///
/// The shape is not proof of a pairing gesture: 0x20 to the broadcast address is also what some ordinary presses
/// send, such as the My press of a Somfy Smoove (corpus `somfy_smoove_oneway_favorite_sx1276`), its short press
/// (corpus `somfy_smoove_oneway_short_press_on_air`) and the UP press of a VELUX 3UR B01 (corpus
/// `velux_3ur_b01_oneway_up_write_private_sx1262`).
///
/// @param oneway CTRL0 1W-protocol bit.
/// @param dst    Frame destination node ID.
/// @param cmd    Frame command byte.
inline bool is_one_way_pairing_gesture(bool oneway, const uint8_t dst[NODE_ID_SIZE], uint8_t cmd) {
  if (!oneway)
    return false;
  if (std::memcmp(dst, BROADCAST_DISCOVER_ALT, NODE_ID_SIZE) != 0)
    return false;
  return cmd == CMD_WRITE_PRIVATE || cmd == CMD_ONEWAY_REMOVE || cmd == CMD_DISCOVER_ALT_REQ;
}

/// Whether a 1W frame arriving at `now` starts a new burst rather than extending the current one
/// — true if no frame has been seen yet, or the gap since the last one reached `quiet_ms` (the
/// previous burst already released any deferred poll). Callers use this to decide whether to
/// reset a burst's start-time tracking; see defer_background_poll_for_1w_activity() for why the
/// burst start (not just the latest frame) needs its own timestamp.
///
/// @param last_1w_activity_ms millis() of the most recent 1W frame before this one; 0 if none
///                             seen since boot.
/// @param now                 Current millis() (this frame's arrival time).
/// @param quiet_ms            Gap after which a previous burst is considered over.
[[nodiscard]] inline bool oneway_burst_started_fresh(uint32_t last_1w_activity_ms, uint32_t now, uint32_t quiet_ms) {
  return last_1w_activity_ms == 0 || (now - last_1w_activity_ms) >= quiet_ms;
}

/// Whether the hub's own one-way transmission moves the devices its identity drives (ADR 0116).
///
/// Only a burst of which at least one copy reached the radio can have been heard by a device, and only a
/// frame that carries a command (a move, a position or a stop) says what the device is to do. An enrollment
/// frame carries none; nothing is followed for it, and nothing for a burst that never left the radio.
///
/// @param transmitted  At least one copy of the burst reached the radio.
/// @param has_intent   The frame that went out decoded to a command (OneWayFrameInfo::has_intent).
[[nodiscard]] inline bool follows_own_oneway_command(bool transmitted, bool has_intent) {
  return transmitted && has_intent;
}

// == Travel estimate of a one-way device (ADR 0127) ==

/// How often a moving estimate is published, in milliseconds.
static constexpr uint32_t TRAVEL_PUBLISH_INTERVAL_MS = 1000;

/// How long a full run takes in each direction, the only thing a one-way device lets the hub know about its speed.
///
/// "Rise" is a run from level 0 to level 1 and "fall" the reverse; the owner decides what the level means (a cover's
/// openness, a lamp's brightness). The two differ because a motor runs faster one way, and a fade need not be
/// symmetric. A zero duration is treated as an instant run, never a division by zero.
struct TravelRates {
  uint32_t rise_ms{0};  ///< Time to run from level 0 to level 1.
  uint32_t fall_ms{0};  ///< Time to run from level 1 to level 0.
};

/// What the hub asks of an estimate. A kind is added here when a device obeys a new intent.
struct TravelIntent {
  /// The kinds of intent.
  enum class Kind : uint8_t {
    STOP,     ///< Freeze where the estimate is.
    GO_TO,    ///< Travel to `level` at the run rate and stop there.
    JUMP_TO,  ///< Be at `level` at once, as a dimmer does that obeys a position frame (ADR 0128).
  };
  Kind kind{Kind::STOP};  ///< What is asked.
  float level{0.0F};      ///< The level to travel to (GO_TO only), 0..1.

  /// A stop.
  [[nodiscard]] static constexpr TravelIntent stop() { return {Kind::STOP, 0.0F}; }
  /// Travel to @p target, clamped to 0..1; 1.0 and 0.0 are the two ends.
  [[nodiscard]] static constexpr TravelIntent go_to(float target) {
    return {Kind::GO_TO, std::clamp(target, 0.0F, 1.0F)};
  }
  /// Be at @p target at once, clamped to 0..1.
  [[nodiscard]] static constexpr TravelIntent jump_to(float target) {
    return {Kind::JUMP_TO, std::clamp(target, 0.0F, 1.0F)};
  }
};

/// The direction an estimate is running in at some moment. Not named RISING/FALLING: the Arduino core defines those
/// as macros.
enum class TravelDirection : uint8_t {
  IDLE,  ///< Not moving: stopped, or arrived.
  UP,    ///< Level going up.
  DOWN,  ///< Level going down.
};

/// The hub's belief about a one-way device: a level it was at, and where it set out to go from there.
///
/// Plain data with no clock inside, so it is a function of (estimate, intent, time): the owner keeps one and feeds it
/// the times of the commands and presses it learns of. The level moves linearly at the TravelRates rate and is never
/// published by the device, so it is an estimate that every error keeps until the next run to an end.
/// The owner chooses where it starts (a cover starts fully open, ADR 0127); the default is idle at level 0.
struct TravelEstimate {
  float level{0.0F};       ///< Level 0..1 at `updated_ms`.
  float target{0.0F};      ///< Where the run set out for; equals `level` when idle.
  uint32_t updated_ms{0};  ///< millis() at which `level` held.
};

/// The level at @p now: the estimate's level moved towards its target at the rate of that direction, and no further
/// than the target.
[[nodiscard]] inline float travel_level_at(const TravelEstimate &estimate, const TravelRates &rates, uint32_t now) {
  // Unsigned subtraction keeps the elapsed time right across the millis() wrap.
  const uint32_t elapsed = now - estimate.updated_ms;
  if (estimate.target > estimate.level) {
    if (rates.rise_ms == 0)
      return estimate.target;
    const float level = estimate.level + (static_cast<float>(elapsed) / static_cast<float>(rates.rise_ms));
    return level > estimate.target ? estimate.target : level;
  }
  if (estimate.target < estimate.level) {
    if (rates.fall_ms == 0)
      return estimate.target;
    const float level = estimate.level - (static_cast<float>(elapsed) / static_cast<float>(rates.fall_ms));
    return level < estimate.target ? estimate.target : level;
  }
  return estimate.level;
}

/// The direction the estimate runs in at @p now: IDLE once it has arrived.
[[nodiscard]] inline TravelDirection travel_direction_at(const TravelEstimate &estimate, const TravelRates &rates,
                                                         uint32_t now) {
  const float level = travel_level_at(estimate, rates, now);
  if (level < estimate.target)
    return TravelDirection::UP;
  if (level > estimate.target)
    return TravelDirection::DOWN;
  return TravelDirection::IDLE;
}

/// The estimate as it stands at @p now: its level moved to now, and idle when the run has arrived.
///
/// A run that lasts a whole duration ends at its end stop whatever the level was before, because the level stops at
/// the target. The owner settles an arrived run, so that the elapsed time never has to span more than one run.
[[nodiscard]] inline TravelEstimate travel_settled(const TravelEstimate &estimate, const TravelRates &rates,
                                                   uint32_t now) {
  const float level = travel_level_at(estimate, rates, now);
  if (level == estimate.target)
    return {level, level, now};
  return {level, estimate.target, now};
}

/// The estimate after the hub learns of an intent at @p now.
[[nodiscard]] inline TravelEstimate travel_after(const TravelEstimate &estimate, const TravelRates &rates,
                                                 const TravelIntent &intent, uint32_t now) {
  const float level = travel_level_at(estimate, rates, now);
  switch (intent.kind) {
    case TravelIntent::Kind::GO_TO:
      return {level, intent.level, now};
    case TravelIntent::Kind::JUMP_TO:
      return {intent.level, intent.level, now};
    case TravelIntent::Kind::STOP:
    default:
      return {level, level, now};
  }
}

/// Whether a running estimate is due to be published again: its direction changed or it ended since the last publish,
/// or a second has passed while it moves. Idle and unchanged is never due.
/// @param moving_now       The estimate's direction now.
/// @param published        The direction at the last publish.
/// @param last_publish_ms  millis() of the last publish.
/// @param now              Current millis().
/// @param interval_ms      Publish period while moving.
[[nodiscard]] inline bool travel_publish_due(TravelDirection moving_now, TravelDirection published,
                                             uint32_t last_publish_ms, uint32_t now, uint32_t interval_ms) {
  if (moving_now != published)
    return true;
  return moving_now != TravelDirection::IDLE && (now - last_publish_ms) >= interval_ms;
}

// == Assumed-state cover of a one-way controller (ADR 0117) ==

/// Percent scale of a one-way position (0 = open, 100 = closed) and its midpoint: a position above it is nearer the
/// closed end.
static constexpr float ONEWAY_COVER_FULL_PERCENT = 100.0F;
static constexpr float ONEWAY_COVER_MIDPOINT_PERCENT = 50.0F;
/// The same midpoint as a level on the cover scale (1.0 open): a level from it up is nearer the open end, as a
/// position at the midpoint opens in oneway_cover_intent_from_frame().
static constexpr float ONEWAY_COVER_NEARER_END_LEVEL =
    1.0F - (ONEWAY_COVER_MIDPOINT_PERCENT / ONEWAY_COVER_FULL_PERCENT);

/// What a command or a press asks of a cover, as the user means it (after the identity's inversion).
enum class OneWayCoverIntent : uint8_t {
  OPEN,   ///< Go fully open.
  CLOSE,  ///< Go fully closed.
  STOP,   ///< Stop where it is.
};

/// What an assumed-state cover shows. A one-way cover has no read, so this is what the hub believes from the
/// commands and presses it knows of, not what the device did.
enum class OneWayCoverState : uint8_t {
  OPEN,     ///< Last heard to open.
  CLOSED,   ///< Last heard to close.
  STOPPED,  ///< Last heard to stop: somewhere between the ends, the position unknown.
};

/// The state an assumed-state cover shows after a command or a press.
///
/// There is no travel time, so a move shows its end state at once and no "moving" phase exists; the rule needs
/// no earlier state, because every intent names its own result.
/// @param intent What the command or the press asked for.
[[nodiscard]] inline OneWayCoverState oneway_cover_state_after(OneWayCoverIntent intent) {
  switch (intent) {
    case OneWayCoverIntent::OPEN:
      return OneWayCoverState::OPEN;
    case OneWayCoverIntent::CLOSE:
      return OneWayCoverState::CLOSED;
    case OneWayCoverIntent::STOP:
    default:
      return OneWayCoverState::STOPPED;
  }
}

/// What a frame asks of the slats of a blind: a tilt to set or a step to turn them by. The slat orientation of a blind
/// is read from the functional parameter ONEWAY_ORIENTATION_FP, which is that orientation for exterior venetian blinds
/// and louvres; a caller that knows the receiver's kind says whether the parameter means a tilt there.
struct OneWayTiltIntent {
  /// Whether `percent` is an angle to set or a change to add.
  enum class Kind : uint8_t {
    SET,   ///< An absolute tilt: `percent` is 0 (closed) to 100 (open).
    STEP,  ///< A relative turn: `percent` is the change in points, positive toward open.
  };
  Kind kind{Kind::SET};
  float percent{0.0F};  ///< The tilt or the change, on the user scale (100 = open).
};

/// The tilt a decoded one-way frame asks for, or nothing when its orientation parameter is absent, "current", "ignore"
/// or outside the two methods that carry a value (tilt_step_tenths_of(), tilt_percent_of()).
///
/// A wheel step of a Situo Variation remote is a STEP, signed toward open as tilt_step_tenths_of() reads it, so it
/// names the same value as the intent text of decode_1w_frame().
/// @param info The frame, from decode_1w_frame().
/// @return The tilt intent, or an empty optional.
[[nodiscard]] inline std::optional<OneWayTiltIntent> oneway_tilt_intent_from_frame(const OneWayFrameInfo &info) {
  if (!info.has_intent)
    return std::nullopt;
  const std::optional<uint16_t> fp = info.functional_parameter(ONEWAY_ORIENTATION_FP);
  if (!fp.has_value())
    return std::nullopt;
  if (const std::optional<float> absolute = tilt_percent_of(*fp); absolute.has_value()) {
    return OneWayTiltIntent{.kind = OneWayTiltIntent::Kind::SET, .percent = *absolute};
  }
  if (const std::optional<int16_t> step = tilt_step_tenths_of(*fp); step.has_value()) {
    return OneWayTiltIntent{.kind = OneWayTiltIntent::Kind::STEP,
                            .percent = static_cast<float>(*step) / ACCESS_PERCENT_UNITS_PER_PERCENT};
  }
  return std::nullopt;
}

/// The slat tilt a one-way cover of an identity that tilts believes its blind has, and whether it believes anything.
///
/// A blind without feedback does not report its slats, so there is no value until the hub has sent or heard an absolute
/// tilt; a wheel step before then has nothing to turn.
struct OneWayTilt {
  float percent{0.0F};  ///< The tilt on the user scale, 0 (closed) to 100 (open); meaningless unless `known`.
  bool known{false};    ///< Whether an absolute tilt was sent or followed since boot (not persisted, ADR 0018).
};

/// The tilt after a frame's tilt intent: an absolute tilt sets it and makes it known; a step turns it by its points and
/// clamps it to 0..100, and only when it is known (a step before the first absolute tilt changes nothing).
/// @param tilt The tilt before the frame.
/// @param intent The frame's tilt intent, from oneway_tilt_intent_from_frame().
/// @return The tilt after it.
[[nodiscard]] inline OneWayTilt oneway_tilt_after(const OneWayTilt &tilt, const OneWayTiltIntent &intent) {
  constexpr float tilt_max = 100.0F;
  if (intent.kind == OneWayTiltIntent::Kind::SET)
    return {.percent = std::clamp(intent.percent, 0.0F, tilt_max), .known = true};
  if (!tilt.known)
    return tilt;
  return {.percent = std::clamp(tilt.percent + intent.percent, 0.0F, tilt_max), .known = true};
}

/// Whether a frame's main parameter is only the carrier of a tilt: "current" (main_parameter_is_current()) with a tilt
/// value behind it. Such a frame moves no travel and is not a stop, whatever its main byte says.
///
/// Only an identity whose kind tilts reads functional parameter 3 as a tilt (oneway_identity_tilts()): on any other
/// kind it means something else, so the frame stays the stop its main parameter says.
/// @param info The frame, from decode_1w_frame().
/// @param reads_tilt Whether the receiving identity's kind has the capability ONEWAY_TILT.
[[nodiscard]] inline bool oneway_main_only_carries_tilt(const OneWayFrameInfo &info, bool reads_tilt) {
  return reads_tilt && main_parameter_is_current(info.main0, info.main1) &&
         oneway_tilt_intent_from_frame(info).has_value();
}

/// What a decoded one-way frame asks of a cover, or nothing when it says nothing a cover can show.
///
/// A stop is a stop, unless its main parameter only carries a tilt (a wheel step: oneway_main_only_carries_tilt()),
/// which says nothing a cover can show. A position is treated as its nearer end. A named position (favourite,
/// ventilation, ...), an unknown value, a heard frame with the wire value that 50 % shares with the force-open alias
/// (oneway_frame_target() resolves none; the hub's own 50 % is a position) and a frame without a command change
/// nothing.
///
/// The main byte is a wire value. An inverted identity's kind has wire 0 = closed, so its position is mirrored
/// here; a stop needs no mirror.
/// @param info    The frame, from decode_1w_frame(): the hub's own transmission or a remote's press.
/// @param inverted Whether the identity's open/close are mirrored on the wire (effective_inverted()).
/// @param reads_tilt Whether the identity's kind has the capability ONEWAY_TILT (oneway_main_only_carries_tilt()).
/// @return The intent, or an empty optional when the frame changes nothing.
[[nodiscard]] inline std::optional<OneWayCoverIntent> oneway_cover_intent_from_frame(const OneWayFrameInfo &info,
                                                                                     bool inverted, bool reads_tilt) {
  if (!info.has_intent || oneway_main_only_carries_tilt(info, reads_tilt))
    return std::nullopt;
  if (info.main0 == POS_STOP)
    return OneWayCoverIntent::STOP;
  const std::optional<float> wire_percent = oneway_frame_target(info);
  if (!wire_percent.has_value())
    return std::nullopt;
  const float user_percent = inverted ? ONEWAY_COVER_FULL_PERCENT - *wire_percent : *wire_percent;
  return user_percent > ONEWAY_COVER_MIDPOINT_PERCENT ? OneWayCoverIntent::CLOSE : OneWayCoverIntent::OPEN;
}

/// What a decoded one-way frame asks of a cover that knows its travel times: a stop, or a position to travel to.
///
/// Same inputs and same "says nothing" cases as oneway_cover_intent_from_frame(), but a position keeps its percentage
/// instead of snapping to the nearer end. A frame whose main parameter only carries a tilt freezes the estimate, as a
/// stop does: the blind stops to turn its slats. The wire mirror of an inverted identity is undone first, so the level
/// is the user's: 1.0 fully open, 0.0 fully closed (the ESPHome cover scale).
/// @param info     The frame, from decode_1w_frame(): the hub's own transmission or a remote's press.
/// @param inverted Whether the identity's open/close are mirrored on the wire (effective_inverted()).
/// @return The intent, or an empty optional when the frame changes nothing.
[[nodiscard]] inline std::optional<TravelIntent> oneway_cover_travel_intent_from_frame(const OneWayFrameInfo &info,
                                                                                       bool inverted) {
  if (!info.has_intent)
    return std::nullopt;
  if (info.main0 == POS_STOP)
    return TravelIntent::stop();
  const std::optional<float> wire_percent = oneway_frame_target(info);
  if (!wire_percent.has_value())
    return std::nullopt;
  const float user_percent = inverted ? ONEWAY_COVER_FULL_PERCENT - *wire_percent : *wire_percent;
  return TravelIntent::go_to(1.0F - (user_percent / ONEWAY_COVER_FULL_PERCENT));
}

/// What a decoded one-way frame asks of a light that knows its fade times: a stop, a fade to an end, or a level.
///
/// The on and off commands are the position frames at the two ends, and a dimmer fades to them, so an end travels
/// like a cover's. A position between the ends sets the level at once, as a Somfy Izymo dimmer does on a bench run
/// (ADR 0128), so it jumps. Same inputs and same "says nothing" cases as oneway_cover_travel_intent_from_frame(),
/// whose level scale it keeps: 1.0 is the open (on) end.
/// @param info     The frame, from decode_1w_frame(): the hub's own transmission or a remote's press.
/// @param inverted Whether the identity's open/close are mirrored on the wire (effective_inverted()).
/// @return The intent, or an empty optional when the frame changes nothing.
[[nodiscard]] inline std::optional<TravelIntent> oneway_light_travel_intent_from_frame(const OneWayFrameInfo &info,
                                                                                       bool inverted) {
  const std::optional<TravelIntent> intent = oneway_cover_travel_intent_from_frame(info, inverted);
  if (intent.has_value() && intent->kind == TravelIntent::Kind::GO_TO && intent->level > 0.0F && intent->level < 1.0F)
    return TravelIntent::jump_to(intent->level);
  return intent;
}

// == A slider value as one-way commands (ADR 0128) ==

/// How a slider value reaches a one-way device that has no "set level" every device obeys.
enum class OneWaySliderWay : uint8_t {
  TIMED,  ///< Open or close towards the value, then one stop when the estimate reaches it.
  FRAME,  ///< One position frame carrying the value.
};

/// What to send for a slider value, and when to stop afterwards.
struct OneWaySliderPlan {
  /// The one command to send now.
  enum class Send : uint8_t {
    NOTHING,   ///< The estimate is already there and at rest.
    OPEN,      ///< Open (on): run towards level 1.
    CLOSE,     ///< Close (off): run towards level 0.
    STOP,      ///< Stop where it is: the estimate is moving and the value is where it is now.
    POSITION,  ///< A position frame carrying `position_percent`.
  };
  Send send{Send::NOTHING};     ///< What to send now.
  uint8_t position_percent{0};  ///< POSITION only: the user's scale, 0 fully open (on), 100 closed (off).
  /// POSITION only: the tilt (0 closed, 100 open, never mirrored) that goes in the same frame, or none for the plain
  /// position. Never set by a timed run.
  std::optional<uint8_t> tilt_percent;
  std::optional<uint32_t> stop_after_ms;  ///< TIMED only: send one stop this long after the command reached the radio.
};

/// What decides whether a one-way position frame carries a tilt: the call's own tilt, the cover's option and the tilt
/// the cover believes its blind has.
struct OneWayTiltRequest {
  std::optional<uint8_t> explicit_tilt;  ///< The tilt the call named, 0-100 (0 closed, 100 open), or none.
  bool with_position{false};             ///< The cover's option `tilt_with_position`: send the known tilt along.
  OneWayTilt known{};                    ///< The tilt the cover believes its blind has.
};

/// The tilt that goes out with a one-way position, or none for the plain position frame.
///
/// A tilt the call names always goes, at any position, the ends included. Otherwise only the option adds the tilt the
/// cover knows, and only for a position strictly between the ends: open, close and a position at an end stay the plain
/// frame a remote's up and down buttons send (Home Assistant's open and close arrive as a value at an end). With no
/// known tilt there is nothing to add.
/// The rule lives here once; the cover and the slider pass values and send what it answers.
/// @param position_percent The position that goes out, on the user's scale (0 fully open, 100 fully closed).
/// @param request The call's tilt, the option and the known tilt.
/// @return The tilt to send in the position frame (0-100, whole points), or none.
[[nodiscard]] inline std::optional<uint8_t> oneway_tilt_for_position(uint8_t position_percent,
                                                                     const OneWayTiltRequest &request) {
  if (request.explicit_tilt.has_value())
    return request.explicit_tilt;
  const bool between_the_ends = position_percent > 0 && position_percent < ONEWAY_COVER_FULL_PERCENT;
  if (!request.with_position || !request.known.known || !between_the_ends)
    return std::nullopt;
  return static_cast<uint8_t>(std::lround(std::clamp(request.known.percent, 0.0F, ONEWAY_COVER_FULL_PERCENT)));
}

/// The command a slider value becomes, from the estimate as it is now.
///
/// TIMED sends open or close towards the value and the stop that ends the run where the estimate reaches it, after the
/// time the rest of the run takes at the rate of its direction. A value at an end sends the plain command and no stop:
/// the device stops at its end stop by itself, which also re-anchors the estimate. A value the estimate is already at
/// sends a stop if it is moving (the user asks it to stay) and nothing if it is at rest. FRAME sends one position
/// frame, whatever the estimate is, and carries the tilt oneway_tilt_for_position() answers; TIMED never carries one.
/// The rule is for lights and covers alike; the level scale is the estimate's, 1.0 open (on), and the position is the
/// user's, which the transmitter mirrors for an inverted identity.
/// @param estimate  The estimate, which owns the clock of @p now.
/// @param rates     Time of a full run each way (rise opens, fall closes).
/// @param now       Current millis().
/// @param requested The level the user asked for, 0..1; clamped.
/// @param way       How a value that is not an end is reached.
/// @param tilt      The tilt the value may carry; a light passes none.
[[nodiscard]] inline OneWaySliderPlan plan_oneway_slider(const TravelEstimate &estimate, const TravelRates &rates,
                                                         uint32_t now, float requested, OneWaySliderWay way,
                                                         const OneWayTiltRequest &tilt = OneWayTiltRequest{}) {
  const float target = std::clamp(requested, 0.0F, 1.0F);
  OneWaySliderPlan plan;
  if (way == OneWaySliderWay::FRAME) {
    plan.send = OneWaySliderPlan::Send::POSITION;
    plan.position_percent = static_cast<uint8_t>(std::lround((1.0F - target) * ONEWAY_COVER_FULL_PERCENT));
    plan.tilt_percent = oneway_tilt_for_position(plan.position_percent, tilt);
    return plan;
  }
  if (target >= 1.0F) {
    plan.send = OneWaySliderPlan::Send::OPEN;
    return plan;
  }
  if (target <= 0.0F) {
    plan.send = OneWaySliderPlan::Send::CLOSE;
    return plan;
  }
  const float level = travel_level_at(estimate, rates, now);
  const bool rising = target > level;
  const uint32_t run_ms = rising ? rates.rise_ms : rates.fall_ms;
  const auto stop_after_ms = static_cast<uint32_t>(std::lround(std::fabs(target - level) * static_cast<float>(run_ms)));
  if (stop_after_ms == 0) {
    // Nothing left to run: ask for a stop only while it is still moving, so the fade does not carry on past the value.
    if (travel_direction_at(estimate, rates, now) != TravelDirection::IDLE)
      plan.send = OneWaySliderPlan::Send::STOP;
    return plan;
  }
  plan.send = rising ? OneWaySliderPlan::Send::OPEN : OneWaySliderPlan::Send::CLOSE;
  plan.stop_after_ms = stop_after_ms;
  return plan;
}

// == Setting a controller identity's next sequence ==

/// @brief Outcome of asking to set an identity's next rolling sequence (see decide_sequence_set()).
struct SequenceSetDecision {
  bool accepted{false};              ///< Whether the new value may be written.
  uint32_t commands_before_wrap{0};  ///< Commands the identity can send from the requested value before it wraps.
  bool kept_at_boot{true};           ///< Whether the next boot resumes from the value, not from `initial_sequence`.
};

/// Decide whether an identity's next sequence may be set to `requested`.
///
/// A receiver obeys a command whose sequence is above the one it remembers and ignores one that is
/// not, and it never accepts one across the wrap from 65535 to 0. So a value above the current
/// one is always safe to set, and any value at or below it is refused unless the caller asked for
/// a lower one explicitly: a device that is in step would then ignore every command until the
/// counter passes its old number again.
///
/// The boot rule (resolve_boot_sequence(), ADR 0114) still applies to the written value: when the
/// identity's `initial_sequence` is above it by less than half the range, the next boot jumps
/// forward to `initial_sequence` before any command is sent, so the caller warns about it.
///
/// @param current Sequence the identity would send next.
/// @param requested Sequence the caller wants it to send next.
/// @param allow_lower Whether a value that is not above `current` is acceptable.
/// @param initial_sequence The identity's configured `initial_sequence`.
/// @return `accepted`, how many commands fit from `requested` up to and including 65535 (a wrapped
///         identity is lost on a receiver that refuses the wrap, so the caller reports it), and
///         whether a reboot keeps `requested`.
[[nodiscard]] inline SequenceSetDecision decide_sequence_set(uint16_t current, uint16_t requested, bool allow_lower,
                                                             uint16_t initial_sequence) {
  SequenceSetDecision decision;
  decision.accepted = requested > current || allow_lower;
  decision.commands_before_wrap = static_cast<uint32_t>(ONEWAY_SEQUENCE_MAX) - requested + 1;
  decision.kept_at_boot = resolve_boot_sequence(requested, initial_sequence) == requested;
  return decision;
}

}  // namespace decisions
}  // namespace home_io_control
}  // namespace esphome
