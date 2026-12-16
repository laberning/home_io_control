#pragma once

/// @file pairing_engine.h
/// @brief Device discovery and key-exchange engine for IO-Homecontrol pairing.
/// @ingroup hioc_hub
///
/// PairingEngine encapsulates all three phases of the IO-Homecontrol pairing flow:
///
/// Phase 1 — Discovery (0x28 → 0x29 → 0x2C → 0x2D):
///   Controller broadcasts a discovery packet. A device in pairing mode responds
///   with its node ID and type/subtype metadata. The controller then sends a discover-confirm
///   (0x2C) directly to that device and, when tuning allows, waits up to
///   `PAIRING_DISCOVER_CONFIRM_TRIES` × `PAIRING_DISCOVER_CONFIRM_ACK_TIMEOUT_MS` for its 0x2D —
///   every real controller in this project's corpus does this before proceeding; see
///   `pairing_discover_confirm` (tuning_config.h) for the mode knob and `run_discover_confirm_step_()`
///   for why the step never fails a pairing attempt.
///
/// Phase 2 — Authenticated Key Exchange (0x31 → 0x3C → 0x32 → 0x33):
///   The controller sends CMD_KEY_INIT (0x31). The device challenges with 0x3C.
///   The controller proves knowledge of the system key and simultaneously
///   transfers the encrypted system key (0x32). The device confirms with 0x33.
///
/// Phase 3 — Configuration (0x6F):
///   The controller sends SetConfig1 to enable automatic device status updates.
///
/// The engine runs the push pairing above and orchestrates the attempt. Two parts of its own take the
/// other direction: KeyPull (pairing_key_pull.h) pulls the key out of a device that hands out its own, and
/// KeyHolderSearch (pairing_key_holders.h) then finds and registers the devices that hold that key. Both are
/// members the engine builds from the collaborators it is given.
///
/// The engine is constructed once by IOHomeControlComponent. It holds double-pointer
/// indirection for the radio driver so test assignments (`comp.radio_ = &mock`) propagate
/// without calling setup(). All radio operations go through ExchangeEngine so that
/// LBT, preamble selection, and frequency hopping are centralised.
///
/// PairingEngine is non-copyable and non-movable because it stores pointer and reference
/// addresses that would dangle in a copy.

#include "proto_frame.h"
#include "proto_codecs.h"
#include "roll_call.h"
#include "hub_pairing.h"
#include "decisions_pairing.h"
#include "decisions_attempts.h"
#include "exchange_engine.h"
#include "device_registry.h"
#include "pairing_advisor.h"
#include "pairing_key_holders.h"
#include "pairing_key_pull.h"
#include "pairing_steps.h"
#include "pairing_telemetry.h"
#include "radio_interface.h"
#include "tuning_config.h"

#include <cstdint>
#include <string>

namespace esphome {
namespace home_io_control {

/// @name Pairing timing constants
/// Timeouts and retry limits for the pairing flow's blocking waits.
///@{
inline constexpr uint32_t PAIRING_DISCOVERY_RESPONSE_TIMEOUT_MS = 2000;  ///< Discovery wait window after sending 0x28.
inline constexpr uint8_t PAIRING_DISCOVERY_MAX_ATTEMPTS = 3;             ///< Retry discovery TX up to this many times.
inline constexpr uint32_t PAIRING_KEY_CHALLENGE_TIMEOUT_MS = 500;  ///< Wait window for the device's 0x3C challenge.
inline constexpr uint8_t PAIRING_DISCOVER_CONFIRM_TRIES = 3;       ///< Max tries for the discover-confirm (0x2C) step.
inline constexpr uint32_t PAIRING_DISCOVER_CONFIRM_ACK_TIMEOUT_MS = 1500;  ///< Wait window per discover-confirm try.
/// Tries for the authenticated name read that checks whether a device took our key although the
/// key exchange did not confirm. Two, not EXCHANGE_RETRY_COUNT: the device answered moments ago, so
/// one retry covers a lost frame, and the check runs only on an attempt that is already failing.
inline constexpr uint8_t PAIRING_KEY_VERIFY_MAX_TRIES = 2;
/// Re-sends of the key-init (0x31) after a missed 0x33 on a slow-turnaround radio, each after
/// the band's retry gap (ExchangeEngine::retry_gap_ms()).
inline constexpr uint8_t PAIRING_KEY_INIT_RESENDS = 2;
/// How recent a RecentOneWayPairingSighting has to be, relative to discover_and_pair() starting,
/// to still count as evidence for this attempt. Generous relative to the doc's "a few seconds"
/// PROG-then-press guidance: real field reports (issue #27) show gaps up to ~4-7 s between the
/// PROG gesture and pressing "Discover & Pair" in the app, so a tight window would reintroduce
/// the same miss it's meant to fix. Not tied to ONEWAY_QUIET_PERIOD_MS (oneway_receiver.h,
/// 700 ms) — that constant is about collapsing one remote's repeat burst, a different, much
/// shorter timescale than "how long ago did the user press PROG."
inline constexpr uint32_t PAIRING_RECENT_ONE_WAY_SIGHTING_WINDOW_MS = 15000;
///@}

/// Outcome of PairingEngine::pair_declared_device(): a refusal before anything was sent, or the
/// result of the attempt that ran.
struct DeclaredPairingResult {
  /// Why the request was refused before anything was sent; nullptr when an attempt ran.
  const char *refusal = nullptr;
  /// True when the device confirmed the key (its `0x33`). Never true on a refusal.
  bool confirmed = false;

  /// @return true when a pairing attempt ran, so the attempt telemetry is fresh.
  [[nodiscard]] bool attempted() const { return this->refusal == nullptr; }
};

/// @brief How a standalone key pull (PairingEngine::pull_key_from()) ended.
enum class PullKeyOutcome : uint8_t {
  PROVEN,    ///< The controller sent a key that differs from the hub's and it is proven: by the controller's own
             ///< 0x3D, or by devices that answered a roll-call under it (PullKeyResult::searched).
  OWN_KEY,   ///< The controller sent the hub's own key: it already shares this hub's key.
  REFUSED,   ///< The controller answered the key request with CMD_ERROR_RESP.
  UNPROVEN,  ///< The controller sent a key nobody proved; it is not printed.
  SILENT,    ///< The controller sent no key.
};

/// Outcome of PairingEngine::pull_key_from(): a refusal before anything was sent, or the result of the
/// attempt that ran.
struct PullKeyResult {
  /// Why the request was refused before anything was sent; nullptr when an attempt ran.
  const char *refusal = nullptr;
  PullKeyOutcome outcome{PullKeyOutcome::SILENT};  ///< How the pull ended (only meaningful when attempted()).
  bool has_refusal_code{false};                    ///< True when `refusal_code` holds a CMD_ERROR_RESP byte.
  uint8_t refusal_code{0};                         ///< The controller's refusal code, for REFUSED.
  bool searched{false};                            ///< True when a search for the devices that hold the key ran.
  /// For a PROVEN key: its check value (six hex digits), which names the key without revealing it, for the event.
  std::string check_value;
  std::string advice;      ///< The pairing advisor's text for the attempt; no key material.
  std::string log_report;  ///< For a PROVEN key with no search: the device-log report that carries the key.

  /// @param why The refusal text.
  /// @return A result for a request refused before anything was sent.
  [[nodiscard]] static PullKeyResult refused(const char *why) {
    PullKeyResult result;
    result.refusal = why;
    return result;
  }

  /// @return true when a pull ran, so the attempt telemetry is fresh.
  [[nodiscard]] bool attempted() const { return this->refusal == nullptr; }
};

/// Owns and drives all three phases of the IO-Homecontrol device pairing flow.
///
/// Constructed once by IOHomeControlComponent; collaborators (radio, exchange engine,
/// device registry) are injected as pointers/references so the engine never outlives them.
/// @ingroup hioc_hub
class PairingEngine {
 public:
  /// Construct the engine with all required collaborators.
  ///
  /// @param radio_ptr  Double pointer into the hub's `radio_` member — survives driver replacement in tests.
  /// @param node_id    Controller 3-byte node ID buffer, owned by the hub.
  /// @param system_key 16-byte AES system key buffer, owned by the hub.
  /// @param tuning     Tuning configuration, owned by the hub.
  /// @param engine     Shared exchange engine for transmit/receive operations.
  /// @param registry   Device registry where paired devices are permanently registered.
  /// @param telemetry  Per-attempt telemetry recorder, owned by the hub.
  /// @param recent_oneway_sighting Most recent 1W pairing-gesture sighting from the hub's normal
  ///        passive RX path, owned by the hub; see RecentOneWayPairingSighting.
  PairingEngine(RadioDriver **radio_ptr, const uint8_t *node_id, const uint8_t *system_key, const TuningConfig *tuning,
                ExchangeEngine &engine, DeviceRegistry &registry, PairingTelemetry &telemetry,
                const RecentOneWayPairingSighting &recent_oneway_sighting);

  /// Non-copyable — stores double-pointer and references into hub member addresses.
  PairingEngine(const PairingEngine &) = delete;
  PairingEngine &operator=(const PairingEngine &) = delete;

  /// Discover and pair a device currently in pairing mode (three-phase orchestrator).
  /// @return true if all three phases completed successfully; false otherwise.
  bool discover_and_pair();

  /// Run the key-exchange phase alone, directed at a device the YAML declares, pushing the key the
  /// exchange engine authenticates it with. Needs the device's pairing window open, as
  /// discover_and_pair() does: outside it the key transfer is ignored.
  /// @param device_id Hexadecimal node ID of a device declared in the YAML.
  /// @return Whether the device confirmed the key, or why the request was refused before anything
  ///         was sent (then no attempt ran and the telemetry still holds the previous one).
  DeclaredPairingResult pair_declared_device(const std::string &device_id);

  /// Pull the key from the controller with the given node ID, with no discovery: the part of Discover & Pair
  /// after discovery, addressed to a node the user names (ADR 0130).
  ///
  /// Runs KeyPull::pull() against a context built from the id (kind remote controller, not low-power). A key the
  /// controller proves with its 0x3D ends the attempt: nothing is registered and nothing more is sent, and the
  /// report carries the device-log text with the key (once). A key it does not prove goes through the key-holder
  /// search under it (register_pulled_key_devices_(), as in Discover & Pair, ADR 0071): devices that answer prove
  /// it, are reported and are registered until reboot, and a key nobody proves is never printed. The attempt is
  /// recorded in the pairing telemetry and advice, so Last Pairing Result shows it. The pulled key is wiped
  /// before this returns.
  /// @param controller Node ID of the controller (NODE_ID_SIZE bytes).
  /// @return The outcome with its advice, or the refusal when the id is the hub's own (nothing sent, the telemetry
  ///         still holds the previous attempt).
  /// \todo Confirm on a real remote in its key-sharing mode (2.4 GHz VELUX remote: "Copy system").
  PullKeyResult pull_key_from(const uint8_t controller[NODE_ID_SIZE]);

  /// Extract node ID, device type, and subtype from a CMD_DISCOVER_RESP frame.
  /// @return The decoded extended discovery fields (manufacturer / Multi Information Byte / length
  ///         flags), so a caller can read the self-reported power class without decoding twice.
  static DiscoveryResponseInfo parse_device_from_discovery(const IoFrame &frame, IoDevice &device,
                                                           std::string &device_id);

 protected:
  // --- Phase helpers (protected; exposed to tests via TestablePairingEngine in test_helpers.h) ---

  /// Phase 1: broadcast discovery command(s) and wait for a device response (0x29).
  /// @param context Pairing context updated on success.
  /// @return ACCEPT on success; NO_RESPONSE or INVALID otherwise.
  decisions::PairingDiscoveryDisposition run_discovery_phase_(pairing::PairingContext &context);

  /// @brief Discover-confirm step (0x2C → 0x2D): sent directly to the just-discovered device,
  /// once per discover_and_pair() attempt, between discovery and the key-exchange retry loop.
  ///
  /// Every real controller in this project's corpus sends 0x2C here. The step **never fails a
  /// pairing attempt**: a refusal, timeout, or `skip` tuning mode all still let the caller proceed
  /// to `run_key_exchange_phase_()` — only the result and log line differ. Applies the
  /// `pairing_key_init_delay_ms` pause afterward for every outcome except `SKIPPED` (see
  /// `tuning_config.h`'s `pairing_discover_confirm`/`pairing_key_init_delay_ms` doc for the modes
  /// and defaults).
  /// @param context Pairing context populated by run_discovery_phase_(); `context.req`/`context.rx`
  ///        are reused as scratch space for the 0x2C/0x2D exchange, same as the other phases.
  /// @return What the step actually observed — see @ref pairing::DiscoverConfirmResult. Not stored
  ///         in `context`: nothing downstream reads it.
  pairing::DiscoverConfirmResult run_discover_confirm_step_(pairing::PairingContext &context);

  /// Phase 2: authenticated key exchange (0x31 → 0x3C → 0x32 → 0x33).
  /// @param context Pairing context populated by run_discovery_phase_().
  /// @return true if key exchange completes; false on any failure.
  bool run_key_exchange_phase_(pairing::PairingContext &context);

  /// Phase 3: send SetConfig1 (0x6F) once; optional. The key exchange's 0x33 already completed
  /// the pairing, so neither the attempt's outcome nor its telemetry depends on this step: no
  /// device on record accepts the frame (see PAIRING_SET_CONFIG1_MAX_TRIES). An unanswered try
  /// is logged as harmless so the preceding "no first response" line isn't read as a failure.
  /// @param context Pairing context with device information from phases 1 and 2.
  void finalize_pairing_configuration_(pairing::PairingContext &context);

  /// Wait for a discovery response (0x29) within timeout_ms with per-chip frequency hopping.
  /// @param timeout_ms     Maximum wait window.
  /// @param packet         Output: raw RadioRxPacket of the accepted discovery frame.
  /// @param response_frame Output: parsed IoFrame of the accepted discovery frame.
  /// @param request_freq   Channel the discovery request went out on; the default listen policy skips it.
  /// @return ACCEPT on success; NO_RESPONSE (no traffic) or INVALID (wrong frames) otherwise.
  decisions::PairingDiscoveryDisposition wait_for_discovery_response_(uint32_t timeout_ms, RadioRxPacket &packet,
                                                                      IoFrame &response_frame,
                                                                      uint32_t request_freq = FREQ_CH2);

  /// Wait for a key-challenge (0x3C) or direct key-confirm (0x33) from the target device.
  /// @param timeout_ms        Maximum wait window.
  /// @param packet            Output: raw RadioRxPacket of the accepted frame.
  /// @param challenge_frame   Output: parsed IoFrame.
  /// @param device_node_id    Expected source node ID (devices paired to).
  /// @return true if a valid challenge or confirm was received; false on timeout.
  bool wait_for_key_challenge_(uint32_t timeout_ms, RadioRxPacket &packet, IoFrame &challenge_frame,
                               const uint8_t device_node_id[NODE_ID_SIZE]);

  /// Wait for one discover-confirm (0x2C) try's answer: a matching 0x2D, a matching
  /// CMD_ERROR_RESP, or nothing recognisable before the window closes.
  ///
  /// Listen policy alternates by try: `discover_confirm_try_rotates(try_index)` selects
  /// `ListenPolicy::ROTATE_ALL_CHANNELS` for the one try that hedges against an off-channel 0x2D,
  /// and `ListenPolicy::HOLD_REQUEST_CHANNEL` (matching every other unicast pairing wait) for the
  /// rest — see that decision's doc for why only one try rotates.
  /// @param try_index 1-based try number, used only to pick the listen policy.
  /// @param context   Pairing context; `context.req` is the 0x2C just transmitted, `context.rx`/
  ///        `context.packet` receive the candidate reply.
  /// @return ACK or ERROR for a matching reply; IGNORE only once the window closes with nothing
  ///         recognised — an unrelated frame arriving mid-window does not end the try, it keeps
  ///         listening.
  decisions::PairingDiscoverConfirmDisposition wait_for_discover_confirm_ack_(uint8_t try_index,
                                                                              pairing::PairingContext &context);

  /// Transmit the 0x32 key transfer and wait for the 0x33 key confirm with retry.
  ///
  /// A device that challenges the key transfer (slow-turnaround chips answering with a fresh 0x3C
  /// instead of confirming directly) is handled inline via `listen_for_key_confirm_()` and
  /// `ExchangeEngine::answer_challenge()` — see their docs. An explicit refusal (REFUSE: a wrong
  /// reply shape, or CMD_ERROR_RESP) must not spend the remaining retries; a challenge is not a
  /// refusal, so it does not return false either — the try only ends without confirming.
  bool wait_for_key_confirm_(pairing::PairingContext &context);

  /// Build CMD_KEY_TRANSFER against the current challenge and wait for the 0x33 confirm; see
  /// run_key_exchange_phase_()'s doc comment for why this is a separate, replayable step.
  /// @param context Pairing context; `context.rx.data` supplies the challenge bytes, `context.req`
  ///        is filled with the outbound 0x32, `context.resp` with the inbound 0x33 on success.
  /// @return true if the device confirmed the key.
  bool transfer_key_and_wait_confirm_(pairing::PairingContext &context);

  /// Re-send the key-init (0x31) after a missed 0x33 on a slow-turnaround radio and carry on with
  /// whatever the device answers: an immediate 0x33, or a fresh challenge that restarts the key
  /// transfer.
  /// @param context Pairing context; `context.key_init` is re-sent, `context.rx` receives the reply.
  /// @param resend  1-based number of this re-send (1..PAIRING_KEY_INIT_RESENDS), for the log.
  /// @return true if the device confirmed the key.
  bool resend_key_init_(pairing::PairingContext &context, uint8_t resend);

  /// @brief Check whether the device took our key although the key exchange did not confirm it.
  ///
  /// A device can accept a key transfer whose 0x33 we never hear, then refuse the next one, so an
  /// unconfirmed key exchange is not proof of failure. Sends one authenticated name read (0x50).
  /// Only a device that challenges the read and then answers it with its name (0x51) has proven it
  /// verifies our MAC with our key. A device that answers without challenging proves nothing, and
  /// counts as "not held".
  /// @param context Pairing context; `context.req`/`context.resp` are reused as scratch.
  /// @return true if the device answered an authenticated request with our key.
  bool verify_device_holds_key_(pairing::PairingContext &context);

  /// @brief Record a pairing that ends with devices found by roll-call: `paired`, `node=` unchanged.
  void finish_paired_by_roll_call_(pairing::PairingContext &context);

  /// @brief Pull the key and end the attempt wherever the pull decides it.
  ///
  /// A foreign key, proven or not, goes to register_pulled_key_devices_(); a failed pull ends the attempt
  /// as refused or failed. The hub's own key from a node no platform drives looks for the devices that
  /// hold it and ends as `paired`, or as `hub_key_returned` with none found. The hub's own key from a device with a
  /// platform is left to the caller, which pairs it as after a push.
  /// @param context Pairing context populated by run_discovery_phase_().
  /// @param[out] paired The attempt's result when it ended here.
  /// @return true when the attempt ended here; false when the caller continues with the push path's ending.
  bool run_pull_and_finish_(pairing::PairingContext &context, bool &paired);

  /// @brief After a pull of a different key: find the devices that hold it, then end the attempt.
  ///
  /// At least one registered responder ends the attempt as `paired`; none ends it as `key_received`.
  /// For an unproven key (`key_proven` false) the responders are the proof: with no device answering, the
  /// attempt ends as `key_exchange_failed` and the key is never printed. Zeroes the pulled key afterwards.
  /// @param context Pairing context holding the pulled key (`has_pulled_key`).
  /// @param key_proven true when the device proved the key with its 0x3D.
  /// @return true when the attempt ended as `paired`.
  bool register_pulled_key_devices_(pairing::PairingContext &context, bool key_proven);

  /// Ask the paired device for its product number and name (IdentityStep), log what the user does next with it (the
  /// YAML snippet, or why there is none), then complete the attempt as paired.
  /// @param context Pairing context with the registered device.
  void report_paired_(pairing::PairingContext &context);

 private:
  /// One `ListenPolicy::HOLD_REQUEST_CHANNEL` listen for the key-transfer confirm wait, called up
  /// to twice per try in `wait_for_key_confirm_()` — once for the initial reply, once more (a
  /// fresh window) after answering a device challenge — so the listen spec, logging, and telemetry
  /// have exactly one owner instead of two copies of the same lambda.
  /// @param context     Pairing context; `context.req` is the outbound 0x32 (the challenge-response
  ///        transcript), `context.resp` receives the candidate reply.
  /// @param try_number  1-based try number, for the timeout log line only.
  /// @param after_challenge True if this is the second, post-challenge listen within the try
  ///        (labelled in the timeout log line so it isn't mistaken for the first).
  /// @return CONFIRM/CHALLENGE/REFUSE for a matching reply; IGNORE on a timeout. A frame from the
  ///         wrong endpoints does not end the listen — it is ignored and the wait continues.
  decisions::PairingKeyConfirmDisposition listen_for_key_confirm_(pairing::PairingContext &context, uint8_t try_number,
                                                                  bool after_challenge);

  /// Convenience accessor returning the current radio driver (dereferences double pointer).
  [[nodiscard]] RadioDriver *radio_() const { return *radio_ptr_; }

  /// Open the attempt: reset telemetry, attach it to the exchange engine, seed it with a recent 1W
  /// pairing gesture, and log the tuning snapshot.
  /// @param opening First log line of the attempt; the tuning snapshot follows it.
  void begin_attempt_(const char *opening);

  /// Register the paired device in the registry (until reboot unless the YAML declares it) and record it
  /// in telemetry.
  /// @param context Pairing context with the device from discovery.
  void register_paired_device_(pairing::PairingContext &context);

  /// Enter COMPLETE and end the attempt as `paired`.
  /// @param context Pairing context of the attempt.
  void complete_paired_(pairing::PairingContext &context);

  /// Record the final outcome, detach telemetry from the exchange engine, and log the
  /// end-of-attempt summary and the advisor's lines (kept in `last_advice_text_`). Called once at every attempt's
  /// exit point.
  /// @param outcome Final disposition of this attempt.
  void finish_pairing_attempt_(PairingOutcome outcome);

  /// Record an RX or RX_REJECT telemetry event for a discovery-response candidate frame.
  /// Factored out of wait_for_discovery_response_() purely to keep that function's cognitive
  /// complexity under the clang-tidy threshold — no behavior beyond the telemetry call.
  /// @param frame Parsed candidate frame.
  /// @param accepted true if the frame was classified as a valid discovery response.
  /// @param rssi RSSI of the captured frame.
  void record_discovery_rx_telemetry_(const IoFrame &frame, bool accepted, int16_t rssi);

  /// Run the push key exchange with its retry loop, then the key-held check if it did not confirm.
  /// @param context Pairing context populated by the discovery phase.
  /// @return true if the device holds our key (confirmed, or proven by verify_device_holds_key_()).
  bool run_push_key_step_(pairing::PairingContext &context);

  RadioDriver **radio_ptr_;
  const uint8_t *node_id_;
  const uint8_t *system_key_;
  const TuningConfig *tuning_;
  ExchangeEngine &engine_;
  DeviceRegistry &registry_;
  PairingTelemetry &telemetry_;
  const RecentOneWayPairingSighting &recent_oneway_sighting_;
  std::string last_advice_text_;  ///< The advisor's messages for the last finished attempt, joined by a space.
  KeyPull key_pull_;              ///< Pulls a key out of a device that hands out its own.
  KeyHolderSearch key_holders_;   ///< Finds and registers the devices that hold a pulled or returned key.
};

}  // namespace home_io_control
}  // namespace esphome
