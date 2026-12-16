#pragma once

/// @file hub_exchange.h
/// @brief Internal exchange-state model for hub-owned authenticated non‑pairing flows.
/// @ingroup hioc_hub
///
/// This module defines the progress-stage enums and context structures used for
/// outbound authenticated exchanges (controller → device) and inbound authentication
/// (device → controller). These are the building blocks that power commands like
/// set_position, request_status, and handling unsolicited status‑update frames.
///
/// Note on the enums: ExchangeEngine's blocking helpers drive control flow through
/// the decisions:: classifiers; the state enums below are written at each step but
/// only read back by the exchange debug snapshot, so log lines can name the stage
/// an exchange reached before failing.
///
/// Exchange lifecycle (outbound):
///   1. Controller sends a command with START flag (e.g., CMD_EXECUTE, CMD_PRIVATE).
///   2. Device may challenge with CMD_CHALLENGE_REQ (0x3C) if it requires auth.
///   3. Controller computes HMAC and responds with CMD_CHALLENGE_RESP (0x3D).
///   4. Device finally sends the response frame (e.g., CMD_PRIVATE_RESP with position).
///
/// Inbound authentication (device-initiated):
///   Device sends a command that requires verification (e.g., CMD_STATUS_UPDATE).
///   Controller challenges with 0x3C, device proves knowledge of system key with 0x3D,
///   controller acknowledges with CMD_STATUS_UPDATE_RESP (0x72).
///
/// Both paths rely on the HMAC construction defined in proto_crypto.h which uses
/// AES-128-ECB to encrypt an IV derived from the original frame bytes and a
/// 6-byte random challenge.
///
/// This header also defines the shared listen primitive's types (ListenPolicy,
/// ReplyDisposition, ListenOutcome, ReplyHandler, ListenSpec) — the single channel-policy-aware
/// wait loop both ExchangeEngine's outbound waits and PairingEngine's waits are built on. See
/// ExchangeEngine::listen() (exchange_engine.h) for the loop itself.

#include "decisions_attempts.h"
#include "proto_frame.h"
#include "proto_timing.h"
#include "radio_interface.h"
#include <cstdint>
#include <functional>
#include <string>

namespace esphome {
namespace home_io_control {

namespace exchange {

/// @brief Progress stages of an outbound authenticated exchange (non‑pairing).
///
/// Recorded for the exchange debug snapshot; never branched on. See the file
/// header note for why this is a stage marker rather than a driving state machine.
enum class OutboundExchangeState : uint8_t {
  IDLE,                 ///< No active exchange; idle state.
  TX_REQUEST,           ///< Request frame transmitted; awaiting first response from device.
  WAIT_FIRST_RESPONSE,  ///< Listening for first response. This may be a challenge (0x3C) or the final response.
  BUILD_AUTH_RESPONSE,  ///< Building the 0x3D challenge response after receiving 0x3C.
  TX_AUTH_RESPONSE,     ///< Auth response (0x3D) transmitted; awaiting device's final reply.
  WAIT_FINAL_RESPONSE,  ///< Listening for the authenticated final response (e.g., status frame).
  SUCCESS,              ///< Exchange completed successfully; device acknowledged.
  FAILED,               ///< Exchange failed (timeout, retries exhausted, or radio error).
};

/// @brief Progress stages of inbound authentication (device‑initiated commands).
///
/// Recorded for the exchange debug snapshot; never branched on. See the file
/// header note for why this is a stage marker rather than a driving state machine.
enum class InboundAuthState : uint8_t {
  IDLE,                     ///< No inbound authentication in progress.
  TX_CHALLENGE,             ///< Challenge (0x3C) sent to device; awaiting 0x3D response.
  WAIT_CHALLENGE_RESPONSE,  ///< Timer running; waiting for device's HMAC proof (0x3D).
  VERIFIED,                 ///< Device successfully authenticated; command is trusted.
  FAILED,                   ///< Authentication failed (timeout or HMAC mismatch).
};

/// @brief Context carried across one outbound authenticated exchange.
struct OutboundExchangeContext {
  OutboundExchangeState state{OutboundExchangeState::IDLE};  ///< Current state machine state.
  uint8_t try_index{0};           ///< Current retry attempt (1‑based within EXCHANGE_RETRY_COUNT).
  bool saw_challenge{false};      ///< True if a 0x3C challenge was received during this exchange.
  uint32_t try_start_ms{0};       ///< millis() when this try began, after any retry gap and before its channel check,
                                  ///< back-off and transmission; the try's `age_ms=` counts from it.
  uint32_t tx_end_ms{0};          ///< millis() when this try's request transmission ended; the reply windows open
                                  ///< here and the try's `wait_ms=` counts from it.
  uint32_t wait_ms{0};            ///< Current timeout window for the active wait (ms).
  uint32_t first_response_ms{0};  ///< Timestamp when the first valid response arrived (for RTT/timing).
  uint32_t first_response_us{0};  ///< micros() at the same moment, for the sub-millisecond challenge-to-0x3D time.
  uint32_t answer_us{0};          ///< Challenge accepted until the 0x3D was sent, for the deferred `Auth challenge`
                                  ///< line (nothing is logged while the final reply is awaited).
  int16_t first_corrected_bit{RX_NOT_CORRECTED};  ///< RadioRxPacket::corrected_bit of the accepted first reply
                                                  ///< (ADR 0171), logged once the quiet window is over.
  uint16_t request_preamble{0};                   ///< Start preamble (bytes) this try's request went out with.
  uint32_t request_freq{0};         ///< Channel (Hz) this try's request went out on, or was last checked on when it
                                    ///< ended as "channel busy"; the 0x3D answer and the replies stay on it.
  uint32_t target_last_seen_ms{0};  ///< When the target was last heard (millis), 0 = unknown; logged as
                                    ///< the try's `age_ms=` so field logs can relate hits to wake state.
  IoFrame rx{};                     ///< Most recent candidate frame received during the exchange.
};

/// @brief Context for a single inbound authentication (device‑initiated command).
struct InboundAuthContext {
  InboundAuthState state{InboundAuthState::IDLE};  ///< Current authentication state.
  IoFrame challenge{};  ///< The 0x3C challenge frame we sent (needed to verify 0x3D response).
};

}  // namespace exchange

/// @brief Which channels a listen covers.
///
/// A property of what is being waited for, not of the radio: a unicast exchange is a conversation
/// pinned to the channel the request went out on, so its reply always lands there too and there is
/// nothing to hop for. A broadcast has no single recipient, though — every device that answers is
/// continuing its own independent channel-hopping rather than joining a pinned conversation, so the
/// channel it happens to be on when it replies is largely decoupled from whichever channel carried
/// the request. Whether "largely" still means "skip the request channel" depends on the replying
/// population: Somfy always-alive roll-call replies land on the request channel about 1 in 149
/// times (skipping it costs almost nothing), while real VELUX low-power roll-call replies have
/// been observed landing there. Shared by @ref ExchangeEngine::listen() and, prospectively, any
/// other caller that waits for a radio reply — hence living beside the primitive rather than
/// folded into one loop's local logic.
enum class ListenPolicy : uint8_t {
  HOLD_REQUEST_CHANNEL,     ///< Never retunes, never slices. Unicast replies.
  ROTATE_ALL_CHANNELS,      ///< CH1->CH2->CH3->CH1. Broadcast whose replies may use any channel, including the
                            ///< request channel (the low-power roll-call pass).
  ROTATE_SKIPPING_REQUEST,  ///< The two channels that are not the request channel. Discovery and the
                            ///< always-alive roll-call pass.
};

/// @brief What the caller wants done with the frame a listen just received.
enum class ReplyDisposition : uint8_t {
  ACCEPT,  ///< This is the frame the caller was waiting for — stop listening, return ACCEPTED.
  IGNORE,  ///< Unparsable / not ours / wrong exchange — keep listening.
  ABORT,   ///< An explicit refusal (e.g. CMD_ERROR_RESP) — stop listening, return ABORTED.
};

/// @brief How one call to @ref ExchangeEngine::listen() ended.
enum class ListenOutcome : uint8_t {
  ACCEPTED,   ///< The handler returned ReplyDisposition::ACCEPT for some received frame.
  ABORTED,    ///< The handler returned ReplyDisposition::ABORT for some received frame.
  TIMED_OUT,  ///< `spec.window_ms` elapsed with no ACCEPT/ABORT.
};

/// @brief Invoked for every packet the radio delivers during a listen, before the listen decides
/// whether to keep waiting.
///
/// @param parsed Points at the caller's own output frame, already filled by `parse()`; nullptr
///   when `parse()` rejected the packet (the exchange waits log that case, the pairing waits do
///   not).
/// @param packet The raw packet, for length/frequency logging.
/// @return What the listen should do next — see @ref ReplyDisposition.
///
/// Keep captures to a few pointers: small callables avoid `std::function`'s heap fallback on the
/// implementations this project builds against.
using ReplyHandler = std::function<ReplyDisposition(const IoFrame *parsed, const RadioRxPacket &packet)>;

/// @brief How the requests of an exchange get onto the air.
enum class ChannelAccess : uint8_t {
  FREE_CHANNEL,      ///< Take a free channel, never send onto a busy one, a new channel each attempt (ADR 0096);
                     ///< the channels are all of them, or the band's wake-up channels for a low-power request.
  WAKE_UP_CHANNELS,  ///< The same, always on the band's wake-up channels and with a low-power request's access time:
                     ///< the steps of pairing and the key pull, whose target may sleep (ADR 0133).
};

/// @brief How one outbound exchange is to run, as the caller states it: one value for
/// ExchangeEngine::send_and_receive() whatever the caller (the hub, pairing, a probe, a test).
///
/// Converts implicitly from a number of tries and from an @ref decisions::AttemptRequest, so a
/// caller that names only its attempts says only that; the other fields default to what an
/// ordinary exchange wants. The engine plans every exchange itself, once, from @ref attempts.
struct ExchangeOptions {
  /// Attempt cap or read kind; the engine builds the exchange's plan from it at the start of the
  /// exchange (decisions::attempt_plan_for_tries() or decisions::attempt_plan()), whose attempt
  /// count is always in `[1, EXCHANGE_MAX_ATTEMPTS]`.
  decisions::AttemptRequest attempts;
  /// Preamble for the request frame in bytes, or 0 for ExchangeEngine::request_preamble_for()'s rule.
  /// An override also switches the low-power wake belief off for the exchange: the caller has
  /// already chosen the preamble. The 0x3D challenge response keeps the driver's response_preamble().
  uint16_t preamble_override{0};
  /// 16-byte key the exchange answers the device's challenge under, or nullptr for
  /// ExchangeEngine::key_for(request.dst). Only a caller that talks to a node the registry has no
  /// record of passes one.
  const uint8_t *key{nullptr};
  /// How the request gets onto the air. The default takes a free channel of all three; a caller that
  /// cannot tell whether its target sleeps says WAKE_UP_CHANNELS. A frame inside a session (no START)
  /// goes out at once on the `freq` the caller names, whichever access is set.
  ChannelAccess channel_access{ChannelAccess::FREE_CHANNEL};
  /// Whether the first-reply wait may accept a challenge the radio corrected by one bit (ADR 0171; ListenSpec::
  /// accepts_corrected_frame). Only the hub's own unicast exchanges set it: pairing, key pulls and probes keep the
  /// plain CRC gate.
  bool accepts_corrected_reply{false};

  ExchangeOptions() = default;
  // NOLINTBEGIN(google-explicit-constructor): the two ways to name attempts convert implicitly, so
  // a caller that only names its attempts is not wrapped in boilerplate
  ExchangeOptions(uint8_t tries) : attempts(tries) {}
  ExchangeOptions(const decisions::AttemptRequest &request) : attempts(request) {}
  // NOLINTEND(google-explicit-constructor)

  /// @brief Whether the exchange treats the receiver's state as unknown (the wake belief,
  /// decisions::wake_belief()): a planned read was marked so.
  [[nodiscard]] bool state_unknown() const { return attempts.planned && attempts.state_unknown; }
  /// @brief These options with the request's preamble fixed to @p preamble_bytes.
  [[nodiscard]] ExchangeOptions with_preamble(uint16_t preamble_bytes) const {
    ExchangeOptions options = *this;
    options.preamble_override = preamble_bytes;
    return options;
  }
  /// @brief These options with the request on the band's wake-up channels (ChannelAccess::WAKE_UP_CHANNELS).
  [[nodiscard]] ExchangeOptions on_wake_up_channels() const {
    ExchangeOptions options = *this;
    options.channel_access = ChannelAccess::WAKE_UP_CHANNELS;
    return options;
  }
  /// @brief These options with the challenge answered under @p exchange_key.
  [[nodiscard]] ExchangeOptions with_key(const uint8_t *exchange_key) const {
    ExchangeOptions options = *this;
    options.key = exchange_key;
    return options;
  }
};

/// @brief What a caller of @ref ExchangeEngine::run_attempts() says after one try.
enum class AttemptVerdict : uint8_t {
  DONE,   ///< The goal is reached; no further try.
  AGAIN,  ///< This try did not get there (a failed transmit counts as such); spend the next one.
  STOP,   ///< Give up at once: the peer answered in a way a repeat cannot change (an explicit refusal).
};

/// @brief How @ref ExchangeEngine::run_attempts() ended.
enum class AttemptRunResult : uint8_t {
  DONE,              ///< A try returned AttemptVerdict::DONE.
  STOPPED,           ///< A try returned AttemptVerdict::STOP.
  TRIES_USED,        ///< Every planned try ran without DONE or STOP.
  BUDGET_EXHAUSTED,  ///< The next try could not finish inside the exchange budget, so it was not started.
};

/// @brief One try of @ref ExchangeEngine::run_attempts(): transmit and listen as the caller needs.
/// @param try_number 1-based number of the try.
/// @param window_ms  How long the plan says this try listens for the first reply.
using TryHandler = std::function<AttemptVerdict(uint8_t try_number, uint16_t window_ms)>;

/// @brief What a listen heard without accepting it — filled by @ref ExchangeEngine::listen() when
/// a caller passes one in ListenSpec::stats.
///
/// A listen that ends empty-handed has two very different stories behind it: nothing reached the
/// radio at all, or something did and was lost or rejected on this side. The radio capture cannot
/// tell them apart after the fact, because every re-arm inside a holding listen clears it; these
/// counters are taken at the moment each event happens instead. Counts saturate at 255.
struct ListenStats {
  uint8_t frames_ignored{0};     ///< Frames the radio delivered that the handler did not accept (wrong
                                 ///< exchange, unrelated traffic, unparsable).
  uint8_t failed_receptions{0};  ///< Receptions the radio started but could not deliver: a holding
                                 ///< listen's early return before its deadline (CRC or length failure).
  uint16_t last_failed_irq{0};   ///< Radio IRQ status captured at the most recent failed reception.
};

/// @brief How one listen window is to be spent — everything @ref ExchangeEngine::listen() needs;
/// everything else is the handler's business.
struct ListenSpec {
  uint32_t window_ms{0};                                    ///< Total time budget for this listen, in milliseconds.
  ListenPolicy policy{ListenPolicy::HOLD_REQUEST_CHANNEL};  ///< Which channels this listen covers.
  /// Channel the request went out on (Hz). Required by ListenPolicy::ROTATE_SKIPPING_REQUEST,
  /// where it names the channel to leave before the first listen; ignored by the other policies.
  uint32_t request_freq{0};
  /// Per-channel dwell for the ROTATE_* policies, in milliseconds; ignored by
  /// ListenPolicy::HOLD_REQUEST_CHANNEL. **0 (the default) means "ask the driver"** —
  /// `listen()` falls back to `radio->hop_dwell_ms(tuning)`, the chip's own answer to "how long
  /// must this radio sit on a channel before it can hear anything at all". Every ROTATE_* call
  /// site today leaves this at 0: discovery and the broadcast roll-call's two passes have no
  /// measured reason to dwell differently from each other. A non-zero value is reserved for the
  /// rare case where one listen *does* have a measured reason to dwell differently from the
  /// others on every chip — a difference that is per-chip and per-loop, not just per-chip, is the
  /// only thing that justifies it; that measurement doesn't exist for any call site today. Not a
  /// tuning knob either way: a constant at the call site, never user-configurable.
  uint32_t dwell_ms{0};
  /// Hop after a frame the handler ignored. Only discovery sets this true (the default): a
  /// broadcast discovery window is full of unrelated traffic and the reply channel is unknown, so
  /// an ignored frame there is no reason to keep spending the window on this channel. The
  /// roll-call is the one rotating listen that sets this false — a reception is positive evidence
  /// the other way: it proves responders are on this channel, and replies arrive spread across the
  /// whole window, so staying put costs nothing.
  bool hop_after_ignored_frame{true};
  /// Extend the listen instead of hopping while the chip reports a preamble or sync word, so an
  /// arriving frame is not cut off mid-reception. Set by both rotating listens (pairing discovery
  /// and the broadcast roll-call): every rotating dwell is short relative to one frame's air time,
  /// so without this guard a reply would routinely get cut off mid-retune.
  bool linger_on_preamble{false};
  /// Length of the preamble/sync extension, in milliseconds. Sized to one frame's air time rather
  /// than to a hop slice, so it is the same on every chip regardless of how long that chip dwells
  /// per channel.
  uint32_t linger_dwell_ms{0};
  /// Called on every hop, for callers that count hops in their own telemetry (pairing does; the
  /// exchange loops do not). Empty by default, in which case no callback fires.
  std::function<void()> on_hop;
  /// Where to count what this listen heard without accepting it; null (the default) counts
  /// nothing. The final-reply wait of an authenticated exchange and the wait for a challenge answer
  /// pass one: their counts are what separates a device that never replied from a reply this side
  /// lost.
  ListenStats *stats{nullptr};
  /// Whether this wait may hand over a frame whose radio corrected one bit to match its CRC (ADR 0171). False (the
  /// default): the radio is not asked to correct, and a corrected packet is dropped. Only the first-reply wait of a
  /// unicast exchange the hub started sets it, and its handler still accepts only the device's own challenge
  /// (decisions::corrected_frame_is_the_requested_challenge()).
  bool accepts_corrected_frame{false};
};

/// @brief How one recorded request/response exchange of the hub ended (IOHomeControlComponent::exchange_and_record_()).
///
/// The hub's bookkeeping has been done when a caller sees it; what a reply means is the caller's to read.
enum class RequestResult : uint8_t {
  FAILED,               ///< No usable reply: silence.
  ACCEPTED_NO_PAYLOAD,  ///< The device accepted a request that needs a payload (not a CMD_EXECUTE) but sent none;
                        ///< bookkept as a failure exactly like FAILED, kept apart only so a caller can say so.
  UNCONFIRMED,          ///< A CMD_EXECUTE the device accepted but never closed; counted as success, no reply frame.
  ERROR_REPLY,          ///< The device refused with CMD_ERROR_RESP; the hub has recorded it.
  REPLY,                ///< The device answered; the caller interprets the reply frame.
};

/// @brief The listen settings every wait for a broadcast's replies shares: a rotating policy with the
/// preamble/sync guard, so a frame arriving while the radio retunes is not cut off.
///
/// `dwell_ms` is left at 0 (the driver's own dwell, see ListenSpec::dwell_ms). The caller adds what is
/// its own: ListenSpec::on_hop for pairing's hop count.
/// @param window_ms Total time budget of the listen.
/// @param policy One of the ROTATE_* policies.
/// @param request_freq Channel the request went out on; read only by ListenPolicy::ROTATE_SKIPPING_REQUEST.
/// @param hop_after_ignored_frame See ListenSpec::hop_after_ignored_frame: true for a window full of
///        unrelated traffic (discovery), false where a reception shows responders on this channel (roll-call).
/// @return The listen settings.
inline ListenSpec rotating_broadcast_listen_spec(uint32_t window_ms, ListenPolicy policy, uint32_t request_freq,
                                                 bool hop_after_ignored_frame) {
  ListenSpec spec;
  spec.window_ms = window_ms;
  spec.policy = policy;
  spec.request_freq = request_freq;
  spec.hop_after_ignored_frame = hop_after_ignored_frame;
  spec.linger_on_preamble = true;
  spec.linger_dwell_ms = PREAMBLE_LINGER_DWELL_MS;
  return spec;
}

}  // namespace home_io_control
}  // namespace esphome