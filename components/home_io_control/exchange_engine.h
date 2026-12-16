#pragma once

/// @file exchange_engine.h
/// @brief Self-contained authenticated exchange engine for IO-Homecontrol 2W.
/// @ingroup hioc_hub
///
/// ExchangeEngine encapsulates the outbound authenticated exchange state
/// machine and the inbound challenge-response authentication path. It owns:
///   - `send_and_receive()` — retry loop with challenge/response support.
///   - `authenticate_request()` — verify a device-initiated command via HMAC.
///   - `collect_broadcast_responses()` — send once, report every matching reply in a window.
///   - Transmit with LBT (listen-before-talk): a request's channel access (a free channel, never a
///     send onto a busy one, ADR 0096) and the fixed-channel check of the other senders; frequency hopping.
///   - Exchange debug snapshot captured on every attempt.
///
/// The engine holds double-pointer and raw-pointer references to its owner's
/// state (radio driver, node/system key, tuning config) so that changes made
/// by the hub after construction (e.g., radio driver allocation in setup(),
/// direct member writes in unit tests) are automatically visible.
///
/// All transmit and channel-hop traffic funnels through this engine: the hub's
/// thin `transmit_frame_()` / `hop_frequency_()` wrappers delegate here, and
/// `PairingEngine` holds a direct reference for its own exchanges.

#include "channel_quiet_level.h"
#include "hub_exchange.h"
#include "decisions_channel.h"
#include "decisions_exchange.h"
#include "decisions_attempts.h"
#include "overheard_frame_observer.h"
#include "proto_frame.h"
#include "proto_timing.h"
#include "radio_interface.h"
#include "transmit_observer.h"
#include "tuning_config.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <utility>

namespace esphome {
namespace home_io_control {

/// @brief Authenticated exchange engine — outbound and inbound protocol flows.
///
/// All timing constants (retry count/delay, response windows) come from
/// proto_timing.h; per-chip dwell overrides are queried from the RadioDriver.
/// @brief What an outbound exchange actually achieved.
///
/// Deliberately not a bool: "the device accepted the command" and "the device told us what
/// happened" are different facts, and some devices only ever deliver the first.
///
/// Some devices challenge a command, authenticate it, execute it, and then transmit nothing for
/// several seconds — up to a dozen — reporting via an asynchronous status update later instead of
/// closing the exchange with a synchronous reply, all well outside the exchange's own response
/// window. Other devices on the same protocol close the exchange properly with a synchronous 0x04
/// (see tests/corpus/captures/exchange/somfy_awning_exchange_open_sx1276.yaml), so the four-frame exchange
/// is real — just not universal, and a caller cannot assume either shape from the command alone.
///
/// SUCCESS_UNCONFIRMED exists so that silence after a real authentication is not treated the same
/// as a request the device may never have heard at all: the two need different retry rules (see
/// decisions::retry_after_unconfirmed_accept_is_safe()) and different reporting to the caller.
/// Silence is not always harmless, though: a device that got the request may still have missed our
/// challenge answer and not acted, which is why a CMD_EXECUTE to a device that may confirm
/// (decisions::execute_target_may_confirm()) is sent once more before this outcome is returned.
enum class ExchangeOutcome : uint8_t {
  FAILED,                 ///< No usable reply; the device may never have heard the request.
  SUCCESS_WITH_RESPONSE,  ///< Device replied; the caller's `response` frame is populated.
  SUCCESS_UNCONFIRMED,    ///< Device authenticated the request — so it received and accepted it —
                          ///< but sent no final response. `response` is NOT populated. Callers that
                          ///< need payload (key exchange) must treat this as failure; callers that
                          ///< only need "the command landed" should treat it as success. For every
                          ///< command but CMD_EXECUTE, this outcome is only returned after the full
                          ///< retry budget is spent; a CMD_EXECUTE gets at most one re-send, and only
                          ///< to a device that may confirm — see
                          ///< decisions::retry_after_unconfirmed_accept_is_safe().
  REFUSED,                ///< Not started: other radio work was running, nothing was sent. Only the hub produces it
                          ///< (IOHomeControlComponent::send_and_receive_()), never the engine, and only through a
                          ///< fault of the hub; IOHomeControlComponent::exchange_and_record_() ends it as a failure
                          ///< that counts nothing against the device.
};

class ExchangeEngine {
 public:
  /// Construct the engine with double-pointer indirection into the hub's
  /// RadioDriver pointer and direct pointers to the node/key byte arrays and
  /// the tuning config. Pointers must remain valid for the lifetime of the
  /// engine (guaranteed because hub owns all referenced members).
  /// @param radio_ptr   Address of the hub's `RadioDriver *radio_` member.
  /// @param node_id     Pointer to the hub's `node_id_[NODE_ID_SIZE]` array.
  /// @param system_key  Pointer to the hub's `system_key_[AES_KEY_SIZE]` array.
  /// @param tuning      Pointer to the hub's `TuningConfig tuning_` member.
  ExchangeEngine(RadioDriver **radio_ptr, const uint8_t *node_id, const uint8_t *system_key,
                 const TuningConfig *tuning);

  // Non-copyable; the hub owns exactly one engine tied to its member addresses.
  ExchangeEngine(const ExchangeEngine &) = delete;
  ExchangeEngine &operator=(const ExchangeEngine &) = delete;

  // -------------------------------------------------------------------------
  // Core exchange API
  // -------------------------------------------------------------------------

  /// Execute an outbound authenticated exchange with retry.
  /// @param request  Frame to transmit (cmd + endpoints already filled).
  /// @param response Populated only for @ref ExchangeOutcome::SUCCESS_WITH_RESPONSE.
  /// @param freq     RF channel frequency (Hz).
  /// @param options  How the exchange runs (see @ref ExchangeOptions). Its attempts are a cap on
  ///        transmit attempts (clamped to [1, EXCHANGE_RETRY_COUNT]; callers whose failure is
  ///        already re-armed elsewhere, a scheduler-owned status poll, pass SCHEDULED_POLL_MAX_TRIES
  ///        so a dead device does not block loop() for the full retry product) or a read kind whose
  ///        plan the engine builds for the request (plan_for_()). This is the one way in: the engine
  ///        plans every exchange itself, and an attempt count outside [1, EXCHANGE_MAX_ATTEMPTS] is
  ///        never run because the plan builders (decisions::attempt_plan_for_tries(),
  ///        decisions::attempt_plan()) never give one. An attempt that cannot finish inside
  ///        `exchange_total_budget_ms` is not started whatever the plan says (try_fits_budget_()),
  ///        except in a plan bounded by its attempt count: a wake-up exchange to a low-power target
  ///        runs all its attempts (decisions::obeys_time_budget(), ADR 0095).
  ///        The attempt plan and the preamble choice are made once, here, from the options.
  /// @return What the device actually told us — see @ref ExchangeOutcome.
  ExchangeOutcome send_and_receive(const IoFrame &request, IoFrame &response, uint32_t freq,
                                   const ExchangeOptions &options = {});

  /// @brief The shape of a loop of tries run by run_attempts().
  struct AttemptRun {
    decisions::AttemptPlan plan;  ///< Number of tries, gap before each further try and the listen windows.
    /// Transmit time of one try (tx_time_ms()). When set, a try after the first starts only if it
    /// fits `exchange_total_budget_ms` (the rule send_and_receive() applies; a plan bounded by its
    /// attempt count skips it, decisions::obeys_time_budget()); empty runs the plan's tries whatever they cost.
    std::optional<uint32_t> budgeted_tx_ms;
  };

  /// A run of @p count tries, each listening @p window_ms, @p gap_ms apart, with no budget: the shape
  /// of the fixed-count retry loops (pairing's key confirm, key check and the like).
  /// @param count     Number of tries; 0 runs none. Not clamped.
  /// @param gap_ms    Wait before each try after the first; 0 for none.
  /// @param window_ms Listen time of every try (handed to the handler, which may ignore it).
  [[nodiscard]] static AttemptRun fixed_attempts(uint8_t count, uint16_t gap_ms, uint16_t window_ms = 0);

  /// Run the tries of @p run: before each try after the first the exchange's step before a try
  /// (budget when the run has one, watchdog feed, gap, retransmit count), then @p on_try, which
  /// transmits and listens as its caller needs and says whether another try follows.
  ///
  /// The attempt and budget rules live here and in send_and_receive() and nowhere else; the two share
  /// the same step before a try. The tries are not clamped to EXCHANGE_MAX_ATTEMPTS, so a caller
  /// can pass whatever count a tuning value gives (0 runs none).
  /// @param run    Tries, gap, windows and the optional budget.
  /// @param on_try Called once per started try, with its 1-based number and listen window.
  /// @return How the run ended; see @ref AttemptRunResult.
  AttemptRunResult run_attempts(const AttemptRun &run, const TryHandler &on_try);

  /// The band the radio is on (RadioDriver::band()): the one description every rule that depends on
  /// the band reads.
  [[nodiscard]] const IoBand &band() const { return (*this->radio_ptr_)->band(); }

  /// What an attempt of a request costs around its transmit on the radio in use
  /// (RadioDriver::attempt_cost()): the one value the attempt plans and the budget guard add.
  [[nodiscard]] AttemptCost attempt_cost() const { return (*this->radio_ptr_)->attempt_cost(); }

  /// The wait before each try after the first, from the band: the gap of the loops that run their
  /// own tries (pairing, the key pull) and of a gapped attempt plan.
  [[nodiscard]] uint16_t retry_gap_ms() const { return this->band().retry_gap_ms; }

  /// The radio's estimate of how long transmitting `frame` on `freq` with `preamble` takes, in
  /// whole milliseconds rounded up; 0 for a frame that does not serialize (it is never sent).
  [[nodiscard]] uint32_t tx_time_ms(const IoFrame &frame, uint32_t freq, uint16_t preamble) const;

  /// The attempt plan for a request sent with an explicit preamble, for a loop that runs its own
  /// attempts (the key pull) under the same budget rule as send_and_receive().
  /// @param kind           What the request is for.
  /// @param low_power      The target is a low-power receiver.
  /// @param request        The request that will be sent (its size sets the transmit estimate).
  /// @param freq           RF channel the request goes out on (Hz).
  /// @param preamble       Preamble the request is sent with, in bytes.
  /// @param last_window_ms Listen time of the last attempt, or 0 for the start reply window
  /// (decisions::start_reply_window_ms()).
  /// @param with_short_lead True when the plan leads with a short attempt (decisions::attempt_plan()).
  [[nodiscard]] decisions::AttemptPlan plan_attempts(decisions::ReadKind kind, bool low_power, const IoFrame &request,
                                                     uint32_t freq, uint16_t preamble, uint16_t last_window_ms = 0,
                                                     bool with_short_lead = false) const;

  /// Authenticate an inbound device command via 0x3C challenge / 0x3D HMAC.
  /// @param request The received inbound frame (e.g., CMD_STATUS_UPDATE).
  /// @param freq    RF channel the frame arrived on.
  /// @return true if HMAC verified under the sender's key (see set_device_key_provider()); false on
  ///         timeout or mismatch.
  bool authenticate_request(const IoFrame &request, uint32_t freq);

  /// The key an exchange with `node` uses: the device's own key when the provider has one, else the hub key.
  /// @param node Node ID (NODE_ID_SIZE bytes) of the device on the other end.
  [[nodiscard]] const uint8_t *key_for(const uint8_t *node) const;

  /// Same as authenticate_request(), but checks the device's 0x3D against `key` instead of the
  /// hub's system key. Used by the key pull to make a device prove it holds the key it just sent.
  /// @param request The device's frame the challenge is about (its cmd + data are the transcript).
  /// @param freq    RF channel to challenge on.
  /// @param key     16-byte key the device's 0x3D must verify against.
  /// @return true if the device answered and its HMAC verified with `key`.
  bool authenticate_request(const IoFrame &request, uint32_t freq, const uint8_t *key);

  /// @brief What one challenge (our 0x3C, the device's 0x3D) came to.
  enum class ChallengeResult : uint8_t {
    VERIFIED,   ///< The device's 0x3D verified under the key.
    NO_ANSWER,  ///< Our 0x3C could not be sent, or no 0x3D came back within the response window.
    MISMATCH,   ///< A 0x3D came back, but it does not verify under the key.
  };

  /// One challenge of `request`'s sender under `key`, telling a lost answer from a wrong one. A caller
  /// may retry a NO_ANSWER; a MISMATCH means the device does not hold `key`. Sends a fresh random
  /// challenge with the radio's response preamble, then listens on the same channel for the whole
  /// response window: only a 0x3D from `request`'s sender to this hub counts (see
  /// decisions::classify_challenge_answer()); any other frame is ignored and the wait goes on. The frame log is held
  /// from before the challenge goes out to the end of the wait (ADR 0111).
  /// @param request The device's frame the challenge is about (its cmd + data are the transcript).
  /// @param freq    RF channel to challenge on.
  /// @param key     16-byte key the device's 0x3D must verify against.
  /// @return See ChallengeResult.
  ChallengeResult challenge_sender(const IoFrame &request, uint32_t freq, const uint8_t *key);

  /// The same, with the caller's challenge bytes and preamble. A caller that challenges again after a
  /// NO_ANSWER passes the same bytes each time, so a 0x3D that arrives late, in the next try's window,
  /// still verifies; a fresh challenge would turn that late answer into a MISMATCH.
  /// @param request   The device's frame the challenge is about (its cmd + data are the transcript).
  /// @param freq      RF channel to challenge on.
  /// @param key       16-byte key the device's 0x3D must verify against.
  /// @param challenge The 6 challenge bytes to send.
  /// @param preamble  Preamble of our 0x3C, in bytes.
  /// @return See ChallengeResult.
  ChallengeResult challenge_sender(const IoFrame &request, uint32_t freq, const uint8_t *key,
                                   const uint8_t challenge[HMAC_SIZE], uint16_t preamble);

  /// @brief Per-reply facts collect_broadcast_responses() hands its caller alongside the frame.
  ///
  /// The engine owns the TX-complete instant and the received packet; the caller cannot
  /// reconstruct either on its own (its own `millis()` taken before the call would include the
  /// transmit itself — hundreds of milliseconds behind a wake-up preamble — and skew latency figures).
  struct BroadcastReplyInfo {
    int16_t rssi_dbm{0};      ///< RSSI of this reply (from the radio's last capture), or RSSI_UNKNOWN_DBM.
    uint32_t rx_freq_hz{0};   ///< Channel the reply was received on (RadioRxPacket::freq_hz).
    uint32_t after_tx_ms{0};  ///< Milliseconds from the request's transmit completing to this reply's delivery.
  };

  /// @brief Invoked for each matching broadcast reply, as it arrives.
  /// @param frame Parsed reply frame (responder's address is `frame.src`).
  /// @param info  RSSI, receive channel, and post-transmit latency for this reply.
  using BroadcastReplyHandler = std::function<void(const IoFrame &frame, const BroadcastReplyInfo &info)>;

  /// Transmit `request` once and hand every matching broadcast reply to `on_reply` within
  /// `window_ms`.
  ///
  /// Unlike send_and_receive(), this neither retries the transmit nor performs any
  /// authentication — a broadcast roll-call has no per-transaction proof, so replies are
  /// informational only (see the caller's protocol notes). Every candidate packet is parsed
  /// and checked against `expected_cmd` and `node_id_` (as the frame's destination); anything
  /// that fails `parse()`, carries a different `cmd`, or is not addressed to us is ignored
  /// without ending collection.
  ///
  /// `policy` selects which channels the listen covers, defaulting to
  /// `ListenPolicy::ROTATE_SKIPPING_REQUEST` (measured: 1 of 149 Somfy always-alive roll-call
  /// replies landed on the request channel — leaving it before the first listen costs almost
  /// nothing). Pass `ListenPolicy::ROTATE_ALL_CHANNELS` for a roll-call whose responders can
  /// reply on the request channel (real VELUX low-power `0x2B`s were observed there).
  /// `ListenPolicy::HOLD_REQUEST_CHANNEL` is not a valid broadcast policy — a broadcast has no
  /// pinned conversation to hold — and callers must not pass it; there is no runtime check for
  /// this because the only non-default caller fixes its policy at compile time.
  ///
  /// This method stores nothing and imposes no capacity: it neither buffers replies nor
  /// deduplicates them, so the same responder answering twice within one window invokes
  /// `on_reply` twice. Storage, deduplication, and any capacity limit belong to the caller,
  /// which knows how little of each reply it actually needs to keep — see
  /// `ManagementActions::scan_paired_devices()`, which decodes each frame on arrival into a
  /// compact record rather than retaining whole frames. Collection always runs to the deadline.
  /// Holds the frame log from before the broadcast to the end of the window (ADR 0111).
  /// @param request       Frame to transmit once (cmd + endpoints already filled).
  /// @param freq          RF channel frequency (Hz) for the initial transmit.
  /// @param expected_cmd  Command byte a reply must carry to be considered.
  /// @param window_ms     How long to listen after the transmit, in milliseconds. The caller
  ///                      owns this budget explicitly (rather than this method reading
  ///                      `tuning_->pairing_discovery_wait_ms` itself) because a caller that
  ///                      transmits more than once needs to divide one total time budget across
  ///                      several calls — see `ManagementActions::scan_paired_devices()`.
  /// @param on_reply      Invoked once per matching reply, before the next packet is awaited, so
  ///                      the handler must be cheap and must not block. Keep captures to a few
  ///                      pointers: small callables avoid std::function's heap fallback on the
  ///                      implementations this project builds against.
  /// @param policy        Which channels to listen on; see above. Defaults to
  ///                      `ListenPolicy::ROTATE_SKIPPING_REQUEST`.
  /// @return Number of matching replies handed to `on_reply` (duplicates included).
  uint8_t collect_broadcast_responses(const IoFrame &request, uint32_t freq, uint8_t expected_cmd, uint32_t window_ms,
                                      const BroadcastReplyHandler &on_reply,
                                      ListenPolicy policy = ListenPolicy::ROTATE_SKIPPING_REQUEST);

  /// @brief The one listen primitive every radio wait loop in this project is built on.
  ///
  /// Listens for up to `spec.window_ms`, applying `spec.policy` (hold the current channel, rotate
  /// all three, or rotate skipping the request channel), and hands every packet the radio
  /// delivers to `on_frame` before deciding whether to keep waiting. See @ref ListenPolicy for the
  /// measurements behind each policy and @ref ListenSpec for what each field controls.
  ///
  /// Parses each received packet into `frame`, so on ListenOutcome::ACCEPTED the caller's `frame`
  /// already holds the accepted frame and `packet` already holds its raw bytes — no copy is
  /// needed. A packet that fails to parse is still handed to `on_frame` (with a null `parsed`
  /// pointer), so a caller that wants to log or count unparsable frames still can.
  ///
  /// A frame `on_frame` ignores prints the frame-log lines held so far (frame_log_flush()), because the wait goes on
  /// and the lines describe the past; a caller that holds the frame log across its wait (ADR 0111) therefore
  /// never overflows the hold buffer on a long wait that hears many frames.
  ///
  /// Any richer result than accept/refuse/timeout — a disposition with more than three values, a
  /// captured "did we see any traffic at all" flag — is the caller's business: capture it in
  /// `on_frame`'s closure and return ACCEPT/IGNORE. `ListenOutcome` itself never grows a fourth
  /// value; that is how a shared primitive would turn back into one loop per caller.
  ///
  /// @param spec    How this listen window is to be spent.
  /// @param packet  Scratch space for the whole listen: holds the last received packet on
  ///   return. On ACCEPTED that is the accepted packet; on ABORTED, the one `on_frame` refused;
  ///   on TIMED_OUT, whatever arrived last (or the caller's initial value, if nothing did).
  /// @param frame   Same lifetime as `packet`, parsed from it: holds the last received frame on
  ///   return, with the same ACCEPTED/ABORTED/TIMED_OUT correspondence as `packet` above.
  /// @param on_frame Invoked for every packet the radio delivers; decides whether to accept,
  ///   abort, or keep listening. See @ref ReplyHandler.
  /// @return ACCEPTED or ABORTED as `on_frame` decided, or TIMED_OUT if `spec.window_ms` elapsed
  ///   first.
  ListenOutcome listen(const ListenSpec &spec, RadioRxPacket &packet, IoFrame &frame, const ReplyHandler &on_frame);

  // -------------------------------------------------------------------------
  // Infrastructure delegated from the hub
  // -------------------------------------------------------------------------

  /// Transmit a raw IoFrame with the given preamble length, on the channel the caller names. A frame
  /// that opens a session (CTRL0 START) listens before talk on the TX channel itself (the radio
  /// checks it inside send_packet(); see RadioTxConfig::cca_threshold_dbm): LBT_MAX_RETRIES checks
  /// LBT_RETRY_DELAY_MS apart, then one send without a check. A frame without START answers within
  /// a session and goes out at once, unchecked (ADR 0045). This is the access of the senders that
  /// keep a fixed channel (discovery broadcasts, the roll-call) and of the frames inside a session; a
  /// frame that opens a session takes a free channel instead (open_session(), send_and_receive(); ADR 0096,
  /// ADR 0133).
  /// @param frame    Frame to transmit.
  /// @param freq     RF frequency in Hz.
  /// @param preamble Preamble length in programmed bytes (e.g. `SHORT_PREAMBLE`, or a
  ///        tuning-configured duration converted with preamble_bytes_for_ms()).
  /// @return true if the radio accepted the packet; false otherwise.
  bool transmit_frame(const IoFrame &frame, uint32_t freq, uint16_t preamble);

  /// How a transmit that took a free channel ended, and where.
  struct ChannelTransmit {
    decisions::ChannelAccessStatus status{decisions::ChannelAccessStatus::FAILED};  ///< How it ended.
    uint32_t freq_hz{0};  ///< The channel it went out on, or was last checked on.
  };

  /// Open a session with @p frame through the channel access of ADR 0096 on the band's wake-up channels
  /// (ADR 0133), for the callers that run their own wait loops (pairing, the key pull): the frame is
  /// never sent onto a channel measured busy (unless `lbt_force_when_busy` says so), and where the set
  /// has more than one channel a busy result moves it to another. The caller keeps the returned channel
  /// for the rest of the session: every later frame goes out on it and every wait listens on it. Logs
  /// and counts a busy end like an attempt of send_and_receive().
  /// @param frame         The frame that opens the session.
  /// @param preamble      Start preamble in programmed bytes.
  /// @param previous_freq Channel to avoid on the first check (the previous try's), 0 for none.
  /// @return How the transmit ended and the channel; only SENT and SENT_FORCED mean the frame is on the air.
  [[nodiscard]] ChannelTransmit open_session(const IoFrame &frame, uint16_t preamble, uint32_t previous_freq);

  /// The channels a frame that opens a session may use now (decisions::request_channels()), from the
  /// radio's band and the frequency to keep away from (the hub's Wi-Fi).
  /// @param wake_up_channels True for the band's wake-up channels (a low-power target, or a step that
  ///        cannot know whether its target sleeps); false for all channels.
  [[nodiscard]] ChannelSet request_channels(bool wake_up_channels) const;

  /// Programmed preamble bytes that last @p ms milliseconds on the active radio. The one door every
  /// preamble duration of the tuning passes through on its way to a transmit (ADR 0097); it forwards
  /// to RadioDriver::preamble_bytes_for_ms().
  /// @param ms Duration in milliseconds.
  /// @return Preamble length in bytes.
  [[nodiscard]] uint16_t preamble_bytes_for_ms(float ms) const;

  /// How long @p bytes programmed preamble bytes last on the active radio; the inverse of
  /// preamble_bytes_for_ms(), forwarding to RadioDriver::preamble_ms_for_bytes().
  /// @param bytes Preamble length in programmed bytes.
  /// @return Duration in milliseconds.
  [[nodiscard]] float preamble_ms_for_bytes(uint16_t bytes) const;

  /// The start preamble (`start_preamble_ms`) of a directed start frame to a mains target, in bytes.
  [[nodiscard]] uint16_t start_preamble() const;

  /// The wake-up preamble (`low_power_wake_ms`) of a start frame to a resting low-power target, in bytes.
  [[nodiscard]] uint16_t wake_preamble() const;

  /// Preamble length for an outbound request frame. A non-start frame keeps the chip's short
  /// response preamble. A start frame gets the tunable wake-up preamble `low_power_wake_ms` only
  /// when it carries `CTRL1_LOW_POWER` (its target is a duty-cycled receiver that must be woken); every
  /// other start frame gets the
  /// runtime-tunable `start_preamble_ms`. For a directed frame, the target's per-device
  /// `low_power` property sets the bit; for the roll-call broadcast, the pass being sent sets it (see
  /// `ManagementActions::scan_paired_devices()`).
  ///
  /// This is the asleep / always-alive rule. `send_and_receive()` may pick a shorter preamble per
  /// try for a low-power target it believes awake (see set_target_evidence_provider()), so the bit and
  /// the preamble agree here but not necessarily on every try there; callers that send once, like
  /// the discover-confirm step, always get the rule above.
  ///
  /// Public so any caller building its own start frame outside `send_and_receive()` — pairing's
  /// discover-confirm step (0x2C) is one such caller — follows the same ADR 0029 rule instead of
  /// re-implementing it next to a second copy.
  /// @param request Frame the preamble is being chosen for.
  /// @return Preamble length in bytes.
  [[nodiscard]] uint16_t request_preamble_for(const IoFrame &request) const;

  /// Send a 0x3D challenge response over `request`'s transcript, proving knowledge of the system
  /// key to whoever sent `challenge`.
  ///
  /// The one place that builds and sends a 0x3D, so the 0x3D transcript rule (HMAC over the
  /// challenged frame's cmd + data, create_challenge_resp()) and the response_preamble() choice
  /// have exactly one owner, shared by the normal inbound-challenge path
  /// (`handle_authentication_()`) and pairing's own post-0x32 challenge wait
  /// (`PairingEngine::wait_for_key_confirm_()`). Does not touch `challenge_round_trips` —
  /// callers that want it counted (handle_authentication_()) increment it themselves; the pairing
  /// path deliberately does not, per that counter's own "no pairing path" doc.
  /// @param request   The frame whose cmd+data the challenger wants proof of (the transcript).
  /// @param challenge The inbound 0x3C carrying the challenge bytes in `challenge.data`.
  /// @param freq      RF channel frequency (Hz) to transmit the 0x3D on.
  /// @param key       16-byte key the 0x3D proves, or nullptr (the default) for key_for(request.dst).
  /// @return true if the 0x3D was built and transmitted; false on a build or transmit failure.
  bool answer_challenge(const IoFrame &request, const IoFrame &challenge, uint32_t freq, const uint8_t *key = nullptr);

  /// @brief Advance the receiver one step along the protocol's channel rotation
  ///   (CH1→CH2→CH3→CH1).
  /// @param skip_freq Channel to pass over, or 0 to rotate through all three. Used by the
  ///   always-alive roll-call pass (and discovery), whose replies almost never come back on the
  ///   channel that asked; the low-power roll-call pass rotates through all three instead.
  void hop_frequency(uint32_t skip_freq = 0);

  /// Hop only if the minimum dwell has elapsed and no frame is currently arriving on this
  /// channel — @ref RadioDriver::reception_in_progress() gates the hop so a reception in
  /// progress is never destroyed mid-arrival (issue #81). A deferred hop does not reset the
  /// dwell timer: it fires on the first call after the reception clears, not a further
  /// HOP_TIME_US later. Right before every QUIET_LEVEL_READING_EVERY_N_HOPS-th hop, while the
  /// receiver sits on the channel it just heard, it takes one RSSI reading for the board's quiet
  /// level (ChannelQuietLevel); never during a reception, and not at all with a fixed
  /// `lbt_rssi_threshold_dbm`.
  /// Called from the hub's `loop()` to honour passive channel scanning.
  void maybe_hop();

  /// The RSSI at or above which a reading makes a channel busy, for requests and for the start frames
  /// of the fixed-channel senders: `lbt_rssi_threshold_dbm` when set, else the limit learned from
  /// the board's own quiet level (decisions::busy_limit_dbm(), ADR 0096).
  [[nodiscard]] int16_t busy_limit_dbm() const;

  /// The tally of idle readings the learned limit comes from; read-only, for diagnostics and tests.
  [[nodiscard]] const ChannelQuietLevel &quiet_level() const { return this->quiet_level_; }

  /// Reset the hop-timer (called after radio init in hub setup()).
  void reset_hop_timestamp();

  // -------------------------------------------------------------------------
  // Transmit observer
  // -------------------------------------------------------------------------

  /// Attach the observer transmit_frame() reports LBT deferrals and sent frames to. One slot:
  /// attaching replaces the previous observer. PairingEngine attaches its PairingTelemetry for
  /// the duration of a `PairingEngine::discover_and_pair()` attempt and detaches it afterwards; outside that,
  /// the slot is empty and reporting is a no-op.
  /// @param observer Non-owning pointer, or nullptr to detach.
  void set_transmit_observer(TransmitObserver *observer) { this->transmit_observer_ = observer; }

  // -------------------------------------------------------------------------
  // Overheard-frame observer
  // -------------------------------------------------------------------------

  /// Attach the observer told about each parsed frame an exchange's first-response or final-response
  /// wait ignores as unrelated (a wall remote's press, a neighbour's traffic). The waits behave
  /// exactly as without an observer. Discovery, pairing, key extraction and inbound authentication
  /// waits do not report. One slot; the hub attaches itself once.
  /// @param observer Non-owning pointer, or nullptr to detach.
  void set_overheard_frame_observer(OverheardFrameObserver *observer) { this->overheard_frame_observer_ = observer; }

  // -------------------------------------------------------------------------
  // Per-target evidence
  // -------------------------------------------------------------------------

  /// @brief Looks up what the hub knows about a destination node (decisions::TargetEvidence).
  /// @param dst Destination node ID (NODE_ID_SIZE bytes) of the request being sent.
  /// @param out Filled with that device's evidence when it is known.
  /// @return false when the destination is not a registered device (no evidence to give).
  using TargetEvidenceProvider = std::function<bool(const uint8_t *dst, decisions::TargetEvidence &out)>;

  /// Install the source of per-target evidence. Installed once, when the hub is constructed. The
  /// provider only looks evidence up; every decision drawn from it stays in the engine — the wake
  /// belief (decisions::wake_belief(), gated by the `low_power_wake_belief` tuning switch) and the
  /// re-send of an unconfirmed CMD_EXECUTE (decisions::retry_after_unconfirmed_accept_is_safe()), so
  /// each decision lives in one place. With no provider installed every low-power exchange keeps
  /// the wake-up preamble (`low_power_wake_ms`) on every try.
  /// @param provider Evidence lookup, or an empty function to detach.
  void set_target_evidence_provider(TargetEvidenceProvider provider) {
    this->target_evidence_provider_ = std::move(provider);
  }

  /// @brief Looks up the system key a device keeps of its own.
  /// @param node Node ID (NODE_ID_SIZE bytes) of the device on the other end of the exchange.
  /// @return The device's AES_KEY_SIZE-byte key, or nullptr when it has none (the hub key applies).
  ///         The pointer must stay valid until the exchange returns.
  using DeviceKeyProvider = std::function<const uint8_t *(const uint8_t *node)>;

  /// Install the source of per-device system keys. Installed once, when the hub is constructed. The
  /// engine picks the key per frame: our `0x3D` is signed with the key of the request's destination,
  /// and an inbound `0x3D` is verified against the key of the request's sender. A node the provider
  /// does not know, or one without a key of its own, uses the hub key, so every call site of
  /// send_and_receive() stays unchanged. With no provider installed every exchange uses the hub key.
  /// @param provider Key lookup, or an empty function to detach.
  void set_device_key_provider(DeviceKeyProvider provider) { this->device_key_provider_ = std::move(provider); }

  /// @brief Forgets a destination's moving evidence.
  /// @param dst Destination node ID (NODE_ID_SIZE bytes) of the request that went unanswered.
  using WakeEvidenceSpentHandler = std::function<void(const uint8_t *dst)>;

  /// Install what to do when an exchange planned on an `AWAKE` belief drew no frame at all: the
  /// receiver did not answer the short preamble a moving one hears, nor the wake-up preamble, so the
  /// belief that it is travelling is spent and the next exchange must lead with the wake-up preamble.
  /// The engine decides when; the hub owns the device record and clears it. Installed once, next to
  /// set_target_evidence_provider().
  /// @param handler Evidence reset, or an empty function to detach.
  void set_wake_evidence_spent_handler(WakeEvidenceSpentHandler handler) {
    this->wake_evidence_spent_handler_ = std::move(handler);
  }

  /// @brief Source of the air frequency the hub keeps its requests away from (its Wi-Fi channel).
  using AvoidFrequencyProvider = std::function<uint32_t()>;

  /// Install the provider of the frequency in Hz that requests keep away from; it returns 0 when
  /// there is none. Channels of the band within decisions::WIFI_CHANNEL_GUARD_HZ of it are left out
  /// of the channels of a request (ADR 0132). With none installed nothing is avoided.
  /// @param provider The frequency source, or an empty function to detach.
  void set_avoid_frequency_provider(AvoidFrequencyProvider provider) {
    this->avoid_frequency_provider_ = std::move(provider);
  }

  /// @brief Source of the random numbers channel access draws its channels and back-offs from.
  using RandomSource = std::function<uint32_t()>;

  /// Install the random source. Installed once, when the hub is constructed (ESPHome's
  /// random_uint32() on firmware, a scripted double in tests). With none installed every draw is 0:
  /// the first channel of decisions::REQUEST_CHANNELS and the shortest back-off.
  /// @param source Random numbers, or an empty function to detach.
  void set_random_source(RandomSource source) { this->random_source_ = std::move(source); }

  // -------------------------------------------------------------------------
  // Exchange debug snapshot
  // -------------------------------------------------------------------------

  /// @brief Whether an exchange's start preamble followed the low-power wake belief, and if not,
  /// why. Reported as the `belief=` field of the exchange-failure log line, so a posted log says
  /// which of these applied instead of one ambiguous "not applied".
  enum class WakeBeliefUse : uint8_t {
    NOT_LOW_POWER,  ///< Not a low-power start frame: there is no wake-up preamble to reorder.
    OVERRIDE,       ///< The caller forced a preamble (pairing's directed frames).
    SWITCHED_OFF,   ///< The `low_power_wake_belief` tuning switch is off.
    NO_PROVIDER,    ///< No evidence source installed (set_target_evidence_provider()).
    APPLIED,        ///< The tries followed the belief in DebugInfo::wake_belief.
  };

  /// Log label for a WakeBeliefUse that is not APPLIED (an applied one logs the belief itself).
  /// @param use Value to name.
  /// @return "not_low_power", "override", "off", "no_provider" or "applied".
  [[nodiscard]] static const char *wake_belief_use_name(WakeBeliefUse use);

  /// @brief Snapshot of the last exchange attempt for diagnostics.
  struct DebugInfo {
    const char *stage{"idle"};                                         ///< Last recorded stage label.
    uint8_t tries{0};                                                  ///< Retry count (1-based).
    uint8_t max_tries{EXCHANGE_RETRY_COUNT};                           ///< Attempt cap this exchange was budgeted for.
    WakeBeliefUse wake_belief_use{WakeBeliefUse::NOT_LOW_POWER};       ///< Whether the tries followed `wake_belief`,
                                                                       ///< and why not if they did not.
    decisions::WakeBelief wake_belief{decisions::WakeBelief::ASLEEP};  ///< Belief the tries followed; only
                                                                       ///< meaningful when `wake_belief_use` is
                                                                       ///< WakeBeliefUse::APPLIED.
    uint16_t last_try_preamble{0};     ///< Preamble (bytes) of the most recent request transmit attempt, 0 = none.
    uint8_t request_cmd{0};            ///< Command ID of the original request.
    bool saw_challenge{false};         ///< True if a 0x3C was seen during this exchange.
    bool execute_resent{false};        ///< True once a CMD_EXECUTE whose first copy went unconfirmed was sent again
                                       ///< in this exchange (ADR 0043, ADR 0139).
    bool capture_valid{false};         ///< True if radio capture is meaningful.
    bool capture_rx_done{false};       ///< True if RxDone IRQ fired.
    bool capture_crc_error{false};     ///< True if CRC error flagged; see RadioCaptureInfo::crc_error.
    uint32_t capture_freq_hz{0};       ///< RF frequency of the captured packet.
    uint16_t capture_irq_status{0};    ///< Raw IRQ register value.
    uint8_t capture_packet_status{0};  ///< Chip packet-status byte.
    uint8_t capture_reported_len{0};   ///< Length reported by radio packet engine.
    uint8_t capture_frame_len{0};      ///< Parsed protocol frame length.
    int16_t capture_rssi_dbm{0};       ///< RSSI of the captured packet (dBm).
    // What the final-reply waits of this exchange heard, counted per event (see ListenStats). The
    // capture fields above keep the *first* informative reception, which in an authenticated
    // exchange is the device's challenge, so they cannot describe the wait for the final reply.
    uint8_t final_waits{0};       ///< Final-reply and challenge-answer waits run.
    uint8_t final_rx_ignored{0};  ///< Frames received during those waits and not accepted as the reply.
    uint8_t final_rx_failed{0};   ///< Receptions started during those waits that could not be decoded.
    uint16_t final_rx_irq{0};     ///< Radio IRQ status at the most recent of those failed receptions.
  };

  /// Clear the debug snapshot and record the upcoming request command.
  void reset_debug(uint8_t request_cmd);

  /// Update the debug snapshot with the current stage and radio capture.
  void record_debug(const char *stage, uint8_t tries, bool saw_challenge);

  /// Log the debug snapshot as a WARN-level structured line.
  /// @param device_id Human-readable device identifier for the log line.
  void log_debug(const char *device_id) const;

  /// Log the debug snapshot for an exchange that ended accepted-but-unconfirmed, at INFO.
  ///
  /// Same fields as log_debug(), different prefix and level: the device challenged us, so this is
  /// not a failure and must not read like one. It is logged at all because the snapshot is the
  /// only evidence of what happened after our challenge answer went out — whether the radio saw
  /// nothing (our answer likely never arrived, and the device never acted) or received something
  /// it could not use (the device answered and this side lost the reply). Without it the whole
  /// path is silent, and a field report has no way to tell those apart.
  /// @param device_id Human-readable device identifier for the log line.
  void log_debug_unconfirmed(const char *device_id) const;

  /// Read-only access to the current debug snapshot.
  [[nodiscard]] const DebugInfo &get_debug() const { return debug_; }

  // -------------------------------------------------------------------------
  // Exchange-engine counters
  // -------------------------------------------------------------------------

  /// @brief Free-running counters for the engine's own retry/parse behavior — not per-device (see
  /// the RSSI/Exchange-Failures per-device sensors for that) and not per-attempt (see DebugInfo for
  /// that). Persist until explicitly reset, so a caller can diff two snapshots across an arbitrary
  /// window. Coverage differs per field, see each field's own comment below: `lbt_retries` is the
  /// one that covers all pairing traffic (pairing's session openers take the same channel access as
  /// requests, its other sends go through transmit_frame()); `retransmits` also covers pairing's retry loops
  /// (run_attempts()); the other two only observe ExchangeEngine's own send_and_receive() path.
  ///
  /// Internal-only, deliberately: nothing outside the unit tests reads counters() today — no HA
  /// sensor, no log line, no periodic dump. Built to back a scripted continuous-operation
  /// reliability test against dedicated bench hardware; that hardware was retired before the test
  /// could run, so no consumer exists yet. Kept anyway (zero runtime cost, no YAML/schema surface,
  /// already tested) as a cheap, ready primitive for whenever someone next needs to debug
  /// exchange-level health — wiring it to a sensor or log line at that point is a small,
  /// self-contained addition, not a redesign.
  struct Counters {
    uint32_t lbt_retries{0};            ///< Busy channel checks (fixed-channel back-offs and the checks of
                                        ///< a request's or a session opener's channel access); covers
                                        ///< pairing traffic too.
    uint32_t channel_busy_attempts{0};  ///< Attempts of send_and_receive() and openings by open_session() that
                                        ///< ended as "channel busy": the access time ran out and nothing was
                                        ///< sent (ADR 0096, ADR 0133).
    uint32_t no_reading_attempts{0};    ///< Attempts of send_and_receive() and openings by open_session() that
                                        ///< ended because the radio gave no reading of the channel: nothing was
                                        ///< sent, and the attempt counts as neither quiet nor busy (ADR 0135).
    uint32_t retransmits{0};            ///< TX attempts beyond the first of send_and_receive() and of
                                        ///< run_attempts() (pairing's retry loops).
    uint32_t challenge_round_trips{0};  ///< Completed 0x3C/0x3D challenge-response cycles, either
                                        ///< direction: a device challenging our outbound command
                                        ///< (handle_authentication_()) or us authenticating an
                                        ///< inbound one (authenticate_request()); no pairing path.
    uint32_t parse_failures{0};         ///< Frames wait_for_first_response_()/wait_for_final_response_()
                                        ///< could not parse; does not count pairing_engine.cpp's own
                                        ///< parse-null sites or collect_broadcast_responses()'s, nor a
                                        ///< damaged first reply (that is damaged_replies).
    uint32_t damaged_replies{0};        ///< Attempts of send_and_receive() whose first-reply wait ended at
                                        ///< once because a damaged reply arrived (ADR 0095's plan then
                                        ///< goes on with the next attempt).
  };

  /// Read-only access to the running counters. No production caller yet — see the Counters
  /// doc comment above.
  [[nodiscard]] const Counters &counters() const { return this->counters_; }

  /// Zero every counter (e.g. to start a fresh measurement window). No production caller yet —
  /// see the Counters doc comment above.
  void reset_counters() { this->counters_ = Counters{}; }

 private:
  // --- listen() helper -------------------------------------------------------

  /// Retune per `skip` (see hop_frequency()) and fire `spec.on_hop` if set. Factored out of
  /// listen() purely to keep that function's cognitive complexity under the clang-tidy
  /// threshold — a member function call doesn't add to the caller's complexity the way an
  /// inline lambda definition does.
  /// @param skip Channel to pass over, or 0 to rotate through all three — see hop_frequency().
  /// @param spec The listen this hop belongs to; only `on_hop` is read.
  void listen_hop_(uint32_t skip, const ListenSpec &spec);

  /// Take one idle reading on the current channel into the quiet-level tally and log what the
  /// learned limit's change deserves (maybe_hop() calls it).
  void note_idle_reading_();

  // --- Transmission shape and the exchange budget ---------------------------

  /// What a challenged try adds to the budget guard once the target has challenged: the final-reply
  /// window, the 0x3D answer's own air time and the setup around its transmit (RadioDriver::tx_setup_ms();
  /// the answer gets no channel check, so that part of the attempt cost is not counted). Counted for every
  /// later try of the exchange (a silent target never adds it).
  /// @param request The request being exchanged (stands in for the 0x3D's size).
  /// @param freq    RF channel (Hz).
  [[nodiscard]] uint32_t final_reply_tail_ms_(const IoFrame &request, uint32_t freq) const;

  /// The exchange budget rule: a try starts only if the whole try, up to the end of the last wait it
  /// can make, ends inside the budget. The try's cost around its transmit is the radio's
  /// (RadioDriver::attempt_cost()).
  /// @param elapsed_ms   Time since the exchange began.
  /// @param gap_ms       Wait before the try is sent.
  /// @param tx_ms        The try's transmit time (tx_time_ms()).
  /// @param window_ms    How long the try then listens for the first reply.
  /// @param auth_tail_ms What a challenged try adds (final_reply_tail_ms_()) once the target has
  ///                     challenged in this exchange, otherwise 0.
  [[nodiscard]] bool try_fits_budget_(uint32_t elapsed_ms, uint32_t gap_ms, uint32_t tx_ms, uint32_t window_ms,
                                      uint32_t auth_tail_ms) const;

  /// What the budget rule needs of one try; see begin_try_().
  struct TryBudget {
    uint32_t tx_ms{0};         ///< The try's transmit time (tx_time_ms()).
    uint32_t auth_tail_ms{0};  ///< What a challenged try adds (final_reply_tail_ms_()), 0 before a challenge.
  };

  /// The step before a try, shared by send_and_receive() and run_attempts(): for a try after the
  /// first, checks the budget (when one is given), feeds the watchdog, waits the gap and counts the
  /// retransmit. The first try starts at once.
  /// @param tries_started Tries started so far (0 for the first).
  /// @param elapsed_ms    Time since the exchange began.
  /// @param gap_ms        Wait before this try; 0 for none (the wait still yields).
  /// @param window_ms     How long this try then listens for the first reply.
  /// @param budget        What the budget rule needs, or empty to start without checking one.
  /// @return false when the budget says this try cannot finish in time (nothing was waited), else true.
  [[nodiscard]] bool begin_try_(uint8_t tries_started, uint32_t elapsed_ms, uint32_t gap_ms, uint32_t window_ms,
                                const std::optional<TryBudget> &budget);

  // --- Outbound exchange step helpers --------------------------------------

  /// Tell the overheard-frame observer, if one is attached, about a frame a wait ignored as unrelated.
  /// The wait has just received @p packet, so the radio's last capture is its own: its RSSI goes along.
  void report_overheard_(const IoFrame &frame, const RadioRxPacket &packet);

  /// Put one request attempt on the air as the exchange's channel access says, record the outcome in
  /// the debug snapshot and the counters, and keep the channel it used in `ctx.request_freq`.
  /// @param request       The request (only a frame that opens a session takes the free-channel access).
  /// @param freq          The caller's channel: where a frame inside a session goes.
  /// @param preamble      Start preamble in bytes.
  /// @param access        The exchange's channel access (ExchangeOptions::channel_access).
  /// @param previous_freq Channel of the previous attempt (0 for the first); a free-channel request avoids it.
  /// @param ctx           The attempt's context; its state turns FAILED unless the request was sent.
  /// @return How the transmit ended; anything but SENT and SENT_FORCED ends the attempt.
  decisions::ChannelAccessStatus transmit_request_(const IoFrame &request, uint32_t freq, uint16_t preamble,
                                                   ChannelAccess access, uint32_t previous_freq,
                                                   exchange::OutboundExchangeContext &ctx);

  /// The free-channel access of a request (ADR 0096): check a channel, move to another one on a busy
  /// result after a random, growing back-off, and send only where the check found it free, until the
  /// access time (decisions::channel_access_budget_ms()) is spent. Ends as CHANNEL_BUSY then, unless
  /// `lbt_force_when_busy` sends on the quietest channel.
  /// @param frame         The frame that opens the session.
  /// @param own_freq      The caller's channel; reported when the frame cannot be serialized.
  /// @param preamble      Start preamble in bytes.
  /// @param previous_freq Channel to avoid on the first check (the previous attempt's), 0 for none.
  /// @param wake_up_channels The frame draws from the band's wake-up channels and has the longer access time
  ///                      (a low-power request, or a step of ChannelAccess::WAKE_UP_CHANNELS).
  [[nodiscard]] ChannelTransmit transmit_with_channel_access_(const IoFrame &frame, uint32_t own_freq,
                                                              uint16_t preamble, uint32_t previous_freq,
                                                              bool wake_up_channels);

  /// One channel check on `tx_config.freq_hz` and, when it finds the channel free, the send: up to
  /// CHANNEL_CHECK_READINGS readings CHANNEL_CHECK_READING_GAP_MS apart, the last of them the radio's
  /// own inside send_packet().
  /// @param buf       Serialized frame.
  /// @param len       Its length.
  /// @param tx_config The transmission; its clear-channel threshold is set here.
  /// @return SENT or FAILED from the radio, CHANNEL_BUSY with the level that made it busy, or NO_READING when
  ///         a reading of the channel was not to be had (ADR 0135).
  [[nodiscard]] TxResult check_channel_and_send_(const uint8_t *buf, uint8_t len, RadioTxConfig &tx_config);

  /// Receive for @p ms on the radio's current channel through listen(), so a frame heard meanwhile
  /// (a remote's press on the channel the hub backs off from) reaches the overheard-frame observer
  /// like one heard inside an exchange's wait.
  void hear_channel_for_(uint32_t ms);

  /// Count and log an attempt that ended without a reading of its channel (ADR 0135).
  /// @param frame The frame that was not sent.
  /// @param freq  The channel that was being checked.
  /// @return The NO_READING result of transmit_with_channel_access_().
  ChannelTransmit no_reading_(const IoFrame &frame, uint32_t freq);

  /// Count a channel check that found the TX channel busy and tell the transmit observer.
  /// @param level_dbm The level that made the channel busy (TxResult::cca_level_dbm).
  void note_busy_check_(int16_t level_dbm);

  /// The last step of every send: log one the radio did not make, report one it made to the transmit
  /// observer.
  /// @param frame     The frame sent.
  /// @param tx_config The transmission it went out with.
  /// @param len       Its wire length.
  /// @param result    The radio's answer to the send (never CHANNEL_BUSY here).
  /// @return Whether the frame went out.
  bool conclude_send_(const IoFrame &frame, const RadioTxConfig &tx_config, uint8_t len, const TxResult &result);

  /// A channel of @p channels other than @p avoid_freq; draws a random number only when there is a
  /// choice.
  [[nodiscard]] uint32_t draw_request_channel_(const ChannelSet &channels, uint32_t avoid_freq) const;

  /// The next random number for channel access: from the installed source, 0 without one.
  [[nodiscard]] uint32_t draw_random_() const { return this->random_source_ ? this->random_source_() : 0; }

  /// Block until the first response arrives or the wait window expires. Releases the frame-log hold unless
  /// the reply is a challenge, whose 0x3D and final reply are the rest of the quiet window (ADR 0111).
  /// @param accepts_corrected_reply ExchangeOptions::accepts_corrected_reply: the wait asks the radio to correct one
  /// bit (ADR 0171) and accepts such a frame only as the challenge of the device @p request went to.
  decisions::ExchangeFirstResponseDisposition wait_for_first_response_(const IoFrame &request,
                                                                       exchange::OutboundExchangeContext &ctx,
                                                                       bool accepts_corrected_reply);

  /// Send the 0x3D challenge response after receiving a 0x3C from the device. Logs nothing and leaves the
  /// frame-log hold in place, so the final reply is noticed while it is on air (ADR 0111); only a failed
  /// answer, after which no final wait follows, releases the hold and prints the deferred line itself.
  /// @param key Key the 0x3D proves, or nullptr for key_for(request.dst).
  bool handle_authentication_(const IoFrame &request, uint32_t freq, exchange::OutboundExchangeContext &ctx,
                              const uint8_t *key);

  /// Block until the final authenticated response arrives or the window expires. Ends the quiet window of
  /// the try: it releases the frame-log hold and prints the deferred `Auth challenge` line (ADR 0111).
  decisions::ExchangeFinalResponseDisposition wait_for_final_response_(const IoFrame &request,
                                                                       exchange::OutboundExchangeContext &ctx);

  /// What follows a try that ended accepted without a closing reply (after_unconfirmed_()).
  struct UnconfirmedFollowUp {
    uint8_t further_tries{0};  ///< Tries the exchange still spends; 0 ends it now.
    /// Least wait before the next try, in ms; the loop waits the longer of this and the plan's gap.
    /// A device still busy acting on the first copy of a CMD_EXECUTE needs it long.
    uint32_t gap_ms{0};
    bool announce{false};  ///< The next try repeats a CMD_EXECUTE: the loop logs it once it starts.
  };

  /// Decide how many more tries follow a try that ended accepted without a closing reply, and how
  /// long the next one waits. Pure apart from the target-evidence lookup: it neither waits nor
  /// checks the budget; the exchange loop does both through begin_try_(). For a CMD_EXECUTE, looks
  /// the target up through the evidence provider; then applies
  /// decisions::retry_after_unconfirmed_accept_is_safe().
  /// @param request           Outbound request frame.
  /// @param unconfirmed_tries Tries of this exchange so far that ended that way (1-based).
  /// @param try_index         The try that just ended (1-based).
  /// @param tries_left        Tries the exchange still allows after this one; 0 ends it here.
  /// @return `further_tries` 0 to end the exchange now; UNCONFIRMED_EXECUTE_MAX_RESENDS for a
  ///         CMD_EXECUTE that is re-sent (with UNCONFIRMED_EXECUTE_RESEND_DELAY_MS as `gap_ms`) and
  ///         UNCONFIRMED_SUBSCRIBE_MAX_RESENDS for a CMD_SUBSCRIBE_EVENT, either of which also caps
  ///         the ordinary failure retries after it; for any other request the tries that bring the
  ///         exchange to EXCHANGE_RETRY_COUNT in all, whatever the plan's attempt count.
  [[nodiscard]] UnconfirmedFollowUp after_unconfirmed_(const IoFrame &request, uint8_t unconfirmed_tries,
                                                       uint8_t try_index, uint8_t tries_left) const;

  /// Add one final-reply or challenge-answer wait's ListenStats to the debug snapshot's `final_*` fields.
  /// @param stats What that wait heard without accepting it.
  void note_final_wait_(const ListenStats &stats);

  /// @brief How the request's start preamble is chosen across one exchange's tries. Resolved once
  /// per exchange by plan_request_preamble_(), then asked for each try.
  struct PreamblePlan {
    uint16_t fixed{0};                                ///< Every try, unless `use` is WakeBeliefUse::APPLIED.
    WakeBeliefUse use{WakeBeliefUse::NOT_LOW_POWER};  ///< APPLIED: order the tries by `belief`.
    decisions::WakeBelief belief{decisions::WakeBelief::ASLEEP};  ///< Only read when APPLIED.
    uint16_t short_preamble{0};  ///< The moving receiver's preamble; only read when APPLIED.
    uint16_t wake_preamble{0};   ///< The resting receiver's wake-up preamble; only read when APPLIED.
    uint32_t last_seen_ms{0};    ///< When the target was last heard (`millis()`), for the per-try `age=` log
                                 ///< field; 0 = never, or the evidence was not looked up (belief not APPLIED).

    /// @param try_index 1-based try number.
    /// @return Preamble in bytes for that try.
    [[nodiscard]] uint16_t for_try(uint8_t try_index) const {
      return use == WakeBeliefUse::APPLIED
                 ? decisions::low_power_try_preamble(belief, try_index, short_preamble, wake_preamble)
                 : fixed;
    }
  };

  /// Decide how `request`'s start preamble is chosen across this exchange's tries. An explicit
  /// override wins; a frame that is not a low-power start frame keeps request_preamble_for()'s rule;
  /// a low-power start frame is ordered by the target's wake belief when the switch is on and a
  /// provider is installed, whatever the exchange's try count. Consults the provider at most once,
  /// so a belief is stable within an exchange.
  /// @param request           Frame being sent.
  /// @param override_preamble Caller-forced preamble in bytes, or 0 for none.
  /// @param state_unknown     The caller has no trustworthy news of the target (decisions::wake_belief()).
  [[nodiscard]] PreamblePlan plan_request_preamble_(const IoFrame &request, uint16_t override_preamble,
                                                    bool state_unknown = false) const;

  /// The attempt plan an exchange runs on, planned from the options' request: a cap on tries from
  /// their count (to a low-power target bounded by that count,
  /// decisions::AttemptPlan::bounded_by_attempts), else the plan of their read kind with the transmit time this engine
  /// estimates for the request (the radio's air time for its start preamble, request_preamble_for()). The one place an
  /// exchange is planned, so every plan agrees with the guard that runs each attempt
  /// (try_fits_budget_()).
  ///
  /// A settling read of a low-power receiver whose state the hub has no news of
  /// (decisions::WakeBelief::UNKNOWN, a status read only) leads with one short attempt before the
  /// wake-up attempts, and the plan, bounded by its attempt count, runs the lead and all of them
  /// (decisions::AttemptPlan::short_lead, bounded_by_attempts). A read with a fixed preamble, a single-try read and a
  /// command have no lead. The plan carries the request's state_unknown mark so the exchange resolves the same belief
  /// when it sends.
  /// @param request       Frame being sent.
  /// @param freq          RF channel it goes out on (Hz).
  /// @param options       What the caller asked of the exchange.
  /// @param preamble_plan The exchange's preamble plan, already made.
  [[nodiscard]] decisions::AttemptPlan plan_for_(const IoFrame &request, uint32_t freq, const ExchangeOptions &options,
                                                 const PreamblePlan &preamble_plan) const;

  /// The start preamble of one try of an exchange run on @p plan: the short start preamble for the
  /// plan's short lead (try 1), otherwise the preamble plan's.
  /// @param plan          The exchange's attempt plan.
  /// @param preamble_plan How the request's preamble is chosen across tries.
  /// @param try_index     1-based try number.
  [[nodiscard]] uint16_t try_preamble_(const decisions::AttemptPlan &plan, const PreamblePlan &preamble_plan,
                                       uint8_t try_index) const;

  /// Spends a device's moving evidence when an exchange planned on an `AWAKE` belief drew no frame at
  /// all (see set_wake_evidence_spent_handler()). Called once, when the exchange has failed.
  /// @param request The exchange's request frame (a STOP never spends the evidence).
  /// @param plan    The preamble plan the exchange was sent with.
  /// @param some_try_is_evidence At least one try was evidence (decisions::silence_is_evidence()); with none,
  ///        nothing is spent: a request that was never sent, or went onto a busy channel, says nothing.
  void spend_wake_evidence_if_silent_(const IoFrame &request, const PreamblePlan &plan, bool some_try_is_evidence);
  /// True while the remaining time the target last reported has not run out (decisions::moving_until_holds()).
  [[nodiscard]] bool still_travelling_by_its_own_count_(const IoFrame &request) const;

  // --- Dependencies (back-references into the hub) -------------------------

  RadioDriver **radio_ptr_;                       ///< Double-pointer: *radio_ptr_ is always the hub's active driver.
  const uint8_t *node_id_;                        ///< Hub's node_id_[NODE_ID_SIZE] array.
  const uint8_t *system_key_;                     ///< Hub's system_key_[AES_KEY_SIZE] array.
  const TuningConfig *tuning_;                    ///< Hub's live TuningConfig (read on every channel check).
  TransmitObserver *transmit_observer_{nullptr};  ///< Non-owning; see set_transmit_observer().
  OverheardFrameObserver *overheard_frame_observer_{nullptr};  ///< Non-owning; see set_overheard_frame_observer().
  TargetEvidenceProvider target_evidence_provider_;            ///< See set_target_evidence_provider().
  DeviceKeyProvider device_key_provider_;                      ///< See set_device_key_provider().
  WakeEvidenceSpentHandler wake_evidence_spent_handler_;       ///< See set_wake_evidence_spent_handler().
  AvoidFrequencyProvider avoid_frequency_provider_;            ///< See set_avoid_frequency_provider().
  RandomSource random_source_;                                 ///< See set_random_source().

  // --- Engine state --------------------------------------------------------

  uint32_t last_hop_us_{0};        ///< Timestamp of the last channel hop (µs, from micros()).
  uint8_t hops_since_reading_{0};  ///< Idle hops since the last quiet-level reading.
  ChannelQuietLevel quiet_level_;  ///< Idle readings per channel; the learned busy limit comes from it.
  BusyLimitLog busy_limit_log_;    ///< What of the learned limit has been logged already.
  DebugInfo debug_{};              ///< Snapshot updated throughout each exchange attempt.
  Counters counters_{};            ///< Free-running counters; see counters()/reset_counters().
};

/// Longest rendered exchange-debug field list, plus headroom for a long command name. Stays well
/// under ESP-IDF's 512-byte log line together with the longest message prefix, so the trailing
/// fields are never cut off on hardware.
static constexpr size_t EXCHANGE_DEBUG_LINE_SIZE = 384;

/// @brief Render the structured field list shared by both exchange-debug log lines.
///
/// A separate function so the rendering is testable on host: the test log macros discard
/// their arguments, so a formatter that writes into a caller's buffer is the only shape whose
/// output a test can assert on.
///
/// @param buf       Destination buffer, EXCHANGE_DEBUG_LINE_SIZE is always enough.
/// @param buf_size  Size of `buf`.
/// @param device_id Human-readable device identifier.
/// @param d         Snapshot to render.
/// @return snprintf()'s return value: the length the full line would have, so a caller (or a
///         test) can detect truncation by comparing it against `buf_size`.
int render_exchange_debug(char *buf, size_t buf_size, const char *device_id, const ExchangeEngine::DebugInfo &d);

}  // namespace home_io_control
}  // namespace esphome
