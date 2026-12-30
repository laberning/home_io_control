#pragma once

/// @file proto_timing.h
/// @brief Physical-layer radio and timing parameters for the IO-Homecontrol protocol.
/// @ingroup hioc_protocol

#include <cstdint>

namespace esphome {
namespace home_io_control {

// ============================================================================
// Physical Layer — Radio Parameters
// ============================================================================

/// IO-Homecontrol uses 3 channels in the 868 MHz SRD band. A one-way (1W) frame goes out on CH2
/// only. In two-way (2W) mode the controller hops across all three channels every ~2.7ms when
/// idle. An ordinary 2W request takes a free channel, a different one on every attempt; a request
/// with the low-power flag stays on the band's wake-up channel (CH2). The wait for a unicast
/// answer holds the channel the request went out on, while a broadcast's replies may arrive on
/// any channel.
static constexpr uint32_t FREQ_CH1 = 868250000;  ///< Channel 1: 868.25 MHz (2W only)
static constexpr uint32_t FREQ_CH2 = 868950000;  ///< Channel 2: 868.95 MHz (1W and 2W; one-way and low-power)
static constexpr uint32_t FREQ_CH3 = 869850000;  ///< Channel 3: 869.85 MHz (2W only)

/// Length of one discovery answer slot. A discovery request opens a window of N such slots; the
/// key-extraction responder answers once, in a random slot from 1 to N, so it never answers at
/// once; the controller collects answers for the whole window before it confirms one.
///
/// Evidence: in our corpus's discovery captures, devices answer a 32-slot search between 13 and
/// 1353 ms after it, inside 33 × 41 ms; a Freebox Delta repeats its 128-slot search about every
/// 5.3 s, which is 128 × 41 ms plus its own turnaround (issue #215).
static constexpr uint32_t DISCOVERY_SLOT_MS = 41;

/// Preamble is a sequence of 0xAA bytes that precedes every frame, set as a duration
/// (ADR 0097): each driver converts a duration into programmed bytes with its own bits per
/// preamble byte (`RadioDriver::preamble_bytes_for_ms()`), so one setting lasts the same on every
/// radio. Any start frame carrying `CTRL1_LOW_POWER` — a directed frame to a low-power target, or
/// the SPE roll-call's low-power frame shape — uses the wake-up preamble (`LOW_POWER_WAKE_MS`) for
/// a duty-cycled receiver; every other start frame uses the runtime-tunable start preamble
/// (`START_PREAMBLE_MS`), which an always-listening receiver detects fine. Every continuation
/// frame (a reply, our challenge or challenge answer, a status-update ACK) uses the radio driver's
/// `response_preamble()`, since both sides are already on the same channel; SHORT_PREAMBLE is the
/// protocol's nominal length of that preamble. The exchange engine derives all of this from the
/// frame (exchange_engine.cpp). The wake-up copy of a one-way `low_power: true` burst lasts the same
/// wake-up duration, `low_power_wake_ms` (default LOW_POWER_WAKE_MS, ADR 0115); the duration from which a preamble
/// counts as a wake-up is WAKE_PREAMBLE_MIN_MS (is_wake_preamble_ms()).
static constexpr uint16_t SHORT_PREAMBLE = 8;  ///< Protocol's nominal length of a continuation preamble

/// The duration from which a preamble counts as a wake-up for a duty-cycled receiver (ADR 0119). Our
/// own threshold, not a protocol value: it is the floor of `low_power_wake_ms`, so every wake-up
/// setting is above it, and it lies above the ceiling of every other preamble setting except
/// `pairing_discovery_preamble_ms`, whose ceiling is the same 300 ms. It is a duration so the same
/// preamble gets the same label on every radio; the caller converts programmed bytes with the
/// driver's own conversion first.
static constexpr float WAKE_PREAMBLE_MIN_MS = 300.0F;

/// Default for `TuningConfig::low_power_wake_ms`: the 2W wake-up in front of a directed start frame
/// to a low-power receiver believed at rest, and the wake-up copy of a one-way `low_power: true`
/// burst (ADR 0115). 510 ms is above the 427 ms that resting battery devices needed (ADR 0095) and
/// two steps of the setting below the shortest wake-up a mains one-way receiver ignored behind a
/// short copy train, 520 ms (ADR 0118). A VELUX KLI 110 remote sends about 600 ms of wake-up, with which
/// all eight commands to two resting VELUX SSL shutters landed on the first try, where 427 ms
/// answered 12 of 16 and 213 ms about half; a device that needs more raises the
/// setting (ADR 0097). The same duration is 2448 bytes on a raw-stream radio and 1958 on the SX1276.
static constexpr float LOW_POWER_WAKE_MS = 510.0F;

/// The shortest wake-up a mains Somfy one-way receiver was seen to ignore: a Somfy Izymo dimmer obeyed a one-way
/// burst (one wake-up copy, then three short copies) with a wake-up of up to 515 ms, obeyed 11 of 30 at 520 ms and
/// 2 of 20 at 525 ms, and ignored every one from 530 to 600 ms; the length on the air was the setting plus 0.1 ms
/// (ADR 0118). The hub warns about a `low_power: true` Somfy-profile identity at or above this duration
/// (decisions::wake_up_too_long_for()); it never rejects or shortens the setting.
/// \todo A two-way Somfy device and a battery Somfy receiver are not measured.
static constexpr float ONEWAY_WAKE_IGNORED_FROM_MS = 520.0F;

/// Default for `TuningConfig::cold_broadcast_reply_preamble_ms` — preamble for a *broadcast* reply
/// to a frame the peer caught via a rotating/hopping listen (currently: only the key-extraction
/// responder's 0x29, the sole `start=true` frame any device-role builder in this codebase
/// produces) — long enough to be reliably caught by a hopping receiver, short enough that
/// sending it doesn't block the loop the way the wake-up preamble does.
///
/// 20 ms sits above the ~13.9 ms preamble real devices put on a discovery reply. A starting
/// point, not yet validated on every radio; runtime-tunable for exactly that reason.
static constexpr float COLD_BROADCAST_REPLY_PREAMBLE_MS = 20.0F;

/// Default for `TuningConfig::start_preamble_ms` — the preamble in front of a directed *start*
/// frame whose target is **not** a low-power / duty-cycled device (`CTRL1_LOW_POWER` clear). An
/// always-listening receiver does not need a wake-up burst, and some receivers never lock onto
/// one that long; a normal start frame gets this shorter preamble instead.
///
/// 10 ms is 48 bytes on a raw-stream radio: on a Somfy Izymo dimmer such a radio answered 60 of 60
/// first tries at 48 bytes against 56 of 71 at 32 (ADR 0042), and a radio that sends 10 bits per
/// byte answered 60 of 60 at 32 bytes, about 8.7 ms. Both need more than about 8 ms on air; 10 ms
/// is the one duration that serves every radio (ADR 0097). A live tuning knob, so a wrong guess
/// costs a number change, not a rebuild.
static constexpr float START_PREAMBLE_MS = 10.0F;

/// Default for `TuningConfig::response_preamble_ms` — preamble of a response/continuation frame
/// sent immediately after receiving from the device (0x3D challenge responses, 0x32 key
/// transfers, and any future frame in that position), giving the peer's receiver time to lock
/// back on after our own TX→RX turnaround.
///
/// 3.5 ms: a radio that sends 10 bits per preamble byte sent 12 bytes, about 3.4 ms, from the
/// start; a raw-stream radio sent 12 bytes, about 2.6 ms, since a field run raised it from 8 (issue
/// #119: a Somfy light's closing reply was lost after 13 of 38 challenges with 8 bytes against 4
/// of 35 with 12). A real controller was observed sending about 101 bits (2.6 ms) of continuation
/// preamble; 3.5 ms is the longer of the two validated durations. It starts the answer about 1 ms
/// later than 2.6 ms, and some devices reject an answer a few milliseconds late (issues #178 and
/// #163), so the margin above it is small (ADR 0097).
static constexpr float RESPONSE_PREAMBLE_MS = 3.5F;

/// How hard a transmission has to work to be heard: the wake-up level the receiver needs. A radio
/// that wakes receivers by preamble length gets the same information from
/// `RadioTxConfig::preamble_len` and may ignore this; a radio that wakes them some other way (a
/// train of frames, for example) reads it instead of guessing from a preamble length.
enum class TxWake : uint8_t {
  NONE,   ///< The receiver is already listening on this channel: the frame continues an exchange.
  SHORT,  ///< The receiver is awake, but may be scanning channels.
  LONG,   ///< The receiver may be duty-cycling.
};

/// True when a preamble of this duration is the wake-up burst for a duty-cycled receiver: it lasts
/// at least WAKE_PREAMBLE_MIN_MS. Every preamble duration tunable except `low_power_wake_ms` and
/// `pairing_discovery_preamble_ms` is capped below the threshold on every radio, and the wake-up
/// floor is at it, so only a real wake-up burst reaches it. The discovery preamble has no compiled
/// default: it follows `start_preamble_ms` (see `effective_discovery_preamble_ms()` in tuning_config.h).
/// @param ms Preamble duration in milliseconds, as the active radio's preamble_ms_for_bytes() gives it.
constexpr bool is_wake_preamble_ms(float ms) { return ms >= WAKE_PREAMBLE_MIN_MS; }

/// The wake-up level of a frame, from the two facts that decide it: whether it starts an exchange
/// (a continuation reaches a receiver that is already listening) and whether its preamble is the
/// wake-up burst.
/// @param start True when the frame opens an exchange.
/// @param preamble_ms Preamble duration in milliseconds.
constexpr TxWake tx_wake_for(bool start, float preamble_ms) {
  if (!start)
    return TxWake::NONE;
  return is_wake_preamble_ms(preamble_ms) ? TxWake::LONG : TxWake::SHORT;
}

/// Preamble/sync linger extension for a rotating listen (`ListenSpec::linger_dwell_ms`): how much
/// longer to stay on a channel once a frame is visibly incoming, so a hop doesn't cut it off
/// mid-reception. Sized to a frame's air time, not to a hop slice, so it does not need to change
/// when a chip's hop slice does. Shared by every rotating listen (pairing discovery, broadcast
/// roll-call): both wait for the same class of short protocol frame, so there is no measured
/// reason for them to differ.
static constexpr uint32_t PREAMBLE_LINGER_DWELL_MS = 15;

/// Base of how long a node acting as a device holds the session's channel after answering a
/// controller, before it scans all channels again. The full hold adds the turnaround time the node
/// advertises in its `0x29` (att_class_ms()), so a controller that waits out that turnaround still
/// finds the node listening. 35 ms is our margin, not a measured device timer: with the default
/// advertised turnaround the hold is 75 ms, above the 16-52 ms in which third-party controllers
/// answered a device's challenge in our corpus (`somfy_oximo40_statuspoll_sx1262`,
/// `somfy_rs100_statuspoll_kig300_sx1276`).
static constexpr uint32_t SESSION_HOLD_BASE_MS = 35;

// This header holds only chip-neutral protocol values. Chip-specific defaults (response
// preamble, post-TX settle, discovery hop slices) live beside their TuningConfig fields in
// tuning_config.h; each driver's exchange dwell constants live in its own header.

/// Timing constants for frequency hopping and response waiting.
static constexpr int32_t HOP_TIME_US = 2700;      ///< Time per channel when hopping (2.7ms)
static constexpr int32_t RESPONSE_WAIT_MS = 500;  ///< Wait for response to non-start frame

/// Wait for a response to a start frame — the first frame of an exchange, and the one a sleeping
/// device has just been woken by.
///
/// This device class replies within a few milliseconds of the carrier dropping, or not at all —
/// it is fast-or-never, not slow. A failure therefore shows up as `saw_challenge=0` with no frame
/// received at all, rather than as a late arrival, so a longer window cannot fix a device that
/// genuinely fails to answer.
///
/// 400 ms sits comfortably above every directly measured reply while keeping a failed exchange
/// inside EXCHANGE_TOTAL_BUDGET_MS, so a dead device does not block the ESPHome loop past its own
/// warning threshold (ADR 0013). This is the start window of IO_868_BAND (proto_band.h), which the
/// attempt plans read through the radio's band. Set `exchange_start_response_wait_ms` in YAML to replace it if a device
/// ever genuinely answers late — but check `wait_ms` in the logs first, since a fast-or-never device is a turnaround
/// problem that a longer window cannot fix.
static constexpr int32_t RESPONSE_START_WAIT_MS = 400;

static constexpr int32_t RESPONSE_AUTH_WAIT_MS =
    RESPONSE_WAIT_MS;  ///< Wait for final response after challenge response
static constexpr int32_t EXCHANGE_RETRY_DELAY_MS =
    250;  ///< Gap between retries within one HA command; IO_868_BAND's gap
/// Attempts per exchange for every caller that has not asked for an attempt plan
/// (decisions::attempt_plan()): a command that is not repeat-safe (decisions::is_repeat_safe_command()),
/// heater registers, management actions and the pairing loops. It is also the ceiling of the
/// count form of ExchangeOptions, and the most copies a challenged
/// request that never closes is followed by, whatever its plan.
static constexpr uint8_t EXCHANGE_RETRY_COUNT = 3;
/// Most attempts any exchange makes, whatever the budget allows: a plan with a long
/// `exchange_total_budget_ms` still stops here, so a dead device is not hammered with 25 copies of
/// a read.
static constexpr uint8_t EXCHANGE_MAX_ATTEMPTS = 9;
/// Attempts a settling read makes to a low-power receiver. Each one leads with the wake-up
/// preamble (~0.43 s on air at the default), so three take longer than the exchange budget and the
/// plan is bounded by its attempt count instead (ADR 0095).
static constexpr uint8_t LOW_POWER_SETTLING_ATTEMPTS = 3;
/// How long the short lead attempt of a read to a low-power receiver in an unknown state listens after
/// the end of its own transmission (decisions::WakeBelief::UNKNOWN, ADR 0079).
///
/// The lead attempt is aimed at a receiver that is travelling: such a VELUX screen answered a short
/// start frame 41 to 47 ms after it (issue #114), and a resting one does
/// not answer it at all, so a longer wait is spent on silence. 100 ms is about twice the slowest of
/// those answers, and keeps the cost of the lead (its transmission, this window and
/// the radio's AttemptCost) near 0.13 s.
static constexpr uint16_t LOW_POWER_SHORT_LEAD_WINDOW_MS = 100;
/// How long a read listens for a low-power receiver's reply after the end of its own transmission,
/// on every attempt.
///
/// Of the 93 low-power-flagged requests this hub transmitted in the corpus (83 captures, see
/// scripts/corpus/reply_latency.py), the median answer came 248 ms after the end of the request,
/// the 90th percentile 299 ms, the 95th 354 ms; 89 came within 400 ms, and the four slower ones took
/// 647 ms (a third-party gateway's pairing), 819 ms and 1639 ms (an RS100 io motor's key exchange)
/// and 4375 ms (a stalled key extraction). 550 ms sits about 1.5 times above the 95th percentile and
/// below every slower sample, so one attempt's window covers a reply that arrives late without
/// waiting for the outliers. Three such attempts behind the default LOW_POWER_WAKE_MS take
/// about 3.2 s, so a low-power plan runs past EXCHANGE_TOTAL_BUDGET_MS
/// (decisions::AttemptPlan::bounded_by_attempts, ADR 0095). This is the low-power window of IO_868_BAND
/// (proto_band.h), which the attempt plans read through the radio's band.
static constexpr uint16_t LOW_POWER_RESPONSE_WAIT_MS = 550;
/// How long an attempt listens for a mains device's reply when another attempt follows it, after
/// the end of its own transmission.
///
/// A mains-powered device answers within a few tens of milliseconds or not at all. Across the
/// corpus, 47 of the 52 start requests this hub sent to a device that is not declared low-power drew
/// their first reply within 98 ms (median 66 ms, scripts/corpus/reply_latency.py --mains); the other
/// five are a stalled key extraction and replies that belong to a later request. On the bench, an
/// Izymo dimmer answered 36 to 42 ms after the start of the hub's transmission (400 exchanges, none
/// retried), its carrier coming up within about 0.1 ms of the end of our frame; a Sunea awning, on
/// every radio the hub drives, answered its challenged status reads 33 to 49 ms after it.
/// 200 ms is twice the slowest of those corpus replies and about four times the bench maximum, and
/// the largest round value for which nine attempts still fit EXCHANGE_TOTAL_BUDGET_MS: the early
/// attempts listen this long and the last one listens the whole start window, so a device that does
/// answer late still gets one full-length listen. Used by decisions::attempt_plan() for mains
/// targets only (a low-power target keeps one window for every attempt).
static constexpr uint16_t EXCHANGE_EARLY_RESPONSE_WAIT_MS = 200;
/// What one attempt of a request costs beyond its transmission and its listen, in two parts a radio
/// states separately (RadioDriver::attempt_cost()). The budget guard and the attempt plan both add
/// them to every attempt (decisions::attempt_fits()), so the plan promises exactly the attempts the
/// guard admits. Both are upper bounds from the bench, rounded up to a whole millisecond (ADR 0149).
struct AttemptCost {
  /// The channel check before a request: the hub's own readings (CHANNEL_CHECK_READINGS minus the
  /// radio's own last one) with their gaps. A frame that is sent without a check (the 0x3D answer to
  /// a challenge) does not pay it.
  uint32_t channel_check_ms{0};
  /// Everything else the radio spends around the transmit: the frequency change, the bus or link
  /// traffic and its own last reading before the first symbol. The transmit time of the frame itself
  /// is not part of it.
  uint32_t setup_ms{0};

  /// What an attempt that starts with a channel check costs.
  [[nodiscard]] constexpr uint32_t total_ms() const { return channel_check_ms + setup_ms; }
};
/// Re-sends allowed for a CMD_EXECUTE the target accepted without a closing reply, within the same
/// exchange and its retry budget. One: a second silent try says the loss is not a one-off, and a
/// third copy of a movement command would only lengthen the blocked loop. See
/// decisions::retry_after_unconfirmed_accept_is_safe().
static constexpr uint8_t UNCONFIRMED_EXECUTE_MAX_RESENDS = 1;
/// Re-sends allowed for a CMD_SUBSCRIBE_EVENT the target accepted without a closing reply. The
/// answer carries the reading (an RS100 Solar io answers the subscription with the event's current
/// value), so a lost answer is worth one more copy; the device accepts repeated subscriptions
/// (issue #156). One, as for an EXECUTE: a second silent try is not a one-off. See
/// decisions::retry_after_unconfirmed_accept_is_safe().
static constexpr uint8_t UNCONFIRMED_SUBSCRIBE_MAX_RESENDS = 1;
/// Gap before that re-send, in place of the plan's retry gap (decisions::AttemptPlan::gap_ms). A
/// device that did act on the first copy is often deaf for about a second while its motor or load
/// switches: on a Somfy awning, a re-send 0.77 s after the first copy drew no challenge at all in
/// 3 of 14 cases. With this gap the re-send goes out about 1.3 s after the first copy, and the
/// whole exchange still fits EXCHANGE_TOTAL_BUDGET_MS. The gap is the total wait: the exchange waits
/// the longer of it and the plan's own gap, so a plan without a gap still re-sends at 750 ms.
static constexpr uint32_t UNCONFIRMED_EXECUTE_RESEND_DELAY_MS = 750;
static_assert(UNCONFIRMED_EXECUTE_RESEND_DELAY_MS >= EXCHANGE_RETRY_DELAY_MS,
              "the re-send gap extends the default retry gap, it never shortens it");

/// How long evidence that a low-power receiver is moving keeps it believed awake enough to hear the
/// short start preamble first. A moving VELUX solar receiver ignores the 1024-byte wake-up
/// preamble but answers the short one, so a command, STOP or poll sent mid-travel must lead with
/// the short one. Sized above the longest cover travel this project has measured; a first estimate
/// that field logs will correct. Past it the receiver is presumed to have finished and fallen back
/// asleep.
static constexpr uint32_t LOW_POWER_MAX_TRAVEL_MS = 120000;

/// Tries for pairing's phase-3 SetConfig1 (0x6F). One: no device on record accepts it (a Somfy
/// Izymo answers `FE 28`, a VELUX SSL solar roller shutter stays silent), so a retry only adds 0.7–0.9 s of blocking
/// and a frame of airtime to every pairing with a silent device. A challenged try still completes its 0x3C/0x3D round
/// within the one try.
static constexpr uint8_t PAIRING_SET_CONFIG1_MAX_TRIES = 1;

/// Exchange tries for a status poll the scheduler owns that only looks at a device that is probably
/// still busy: every poll of a tracked device that is not a settling read
/// (decisions::scheduled_poll_read_kind()).
///
/// Such a poll's failure is re-armed by the backoff ladder (STATUS_RETRY_AFTER_FAIL_MS and its
/// successors), so the ladder *is* its retry mechanism; stacking blocking in-exchange tries on top
/// of it buys no freshness and costs blocked loop() time while a device is unresponsive (e.g. an
/// actuator mid-manoeuvre). The progress poll fires seconds after a command, squarely inside the
/// manoeuvre, so keeping it a single try is what lets a STOP a user presses mid-move dispatch
/// promptly, and it spares the air a burst of requests the device cannot answer yet. This is a
/// deliberate airtime choice, not a default. A heater's poll takes this count outside the ladder
/// band too (decisions::scheduled_poll_max_tries()).
static constexpr uint8_t SCHEDULED_POLL_MAX_TRIES = 1;

/// Ladder positions at which a scheduler-owned status poll is a settling read again.
///
/// The single try above is right at both ends of the backoff ladder and wrong in the middle. At the
/// first slot after a command the device is still executing the manoeuvre: its silence is expected,
/// retries cannot change that, and blocking loop() would delay a STOP the user presses mid-move.
/// Once a device has missed several slots in a row it is unreachable rather than merely asleep, and
/// retries are just as pointless. In between sits the slot where the manoeuvre has just ended and
/// the device is awake again but duty-cycled: one listen samples its receive window once, while a
/// settling read (decisions::attempt_plan() with decisions::ReadKind::SETTLING) samples it as often
/// as the exchange budget allows, and a success there also clears the failure streak and ends the
/// backoff.
///
/// Counted in consecutive silent failures already recorded when the poll is dispatched, so 0 is the
/// post-command settle poll and 1..3 are the ~5 s / ~15 s / ~30 s ladder slots after it, roughly
/// t+8 s to t+53 s, spanning every cover travel time this project has measured. For a device
/// believed travelling the ladder, and so this band, starts only after its first
/// MOVING_POLL_MISSES_SKIPPED misses, which keep the normal cadence. An auth-shaped streak is
/// excluded entirely: a device that answers with a 0x3C challenge is awake, so extra attempts buy no
/// wake-up, and an auth try is the most expensive shape the engine runs.
///
/// The poll after an accepted STOP and the poll confirming a stop off target are settling reads
/// whatever the counters say: nothing is moving then, and the user's next action waits on exactly
/// that reading.
static constexpr uint8_t SCHEDULED_POLL_RETRY_GRACE_FIRST_FAILURE = 1;
static constexpr uint8_t SCHEDULED_POLL_RETRY_GRACE_LAST_FAILURE = 3;

/// Delay before polling after overheard remote traffic: another controller's frame to a registered
/// device, and, by default, a linked-remote press (its `remote_activity_poll_delay_ms` tuning
/// default; ADR 0080).
static constexpr uint32_t REMOTE_ACTIVITY_STATUS_POLL_DELAY_MS = 2000;

/// Wall-clock ceiling on one whole exchange, retries included.
///
/// The attempt count times (long preamble + response window + retry gap) is what determines how
/// long a failing command blocks the ESPHome loop, and that blocking also starves the receive path
/// the rest of the exchange depends on. ESPHome itself warns when one operation takes longer than
/// 2550 ms (ADR 0013); this budget must stay under that threshold.
///
/// So the attempt count is a maximum, not a promise: an attempt only starts if it can finish inside
/// the budget. Elapsed time, plus the gap before the attempt, plus the radio's estimate of its
/// transmit time (`RadioDriver::tx_air_time_us()`), plus the radio's cost around a transmit (its channel check
/// and setup, `RadioDriver::attempt_cost()`), plus the window it then listens, plus the final
/// reply window when the target has already challenged in this exchange, must stay below the
/// budget. Counting the window and the final wait keeps a slow listen from running an exchange past
/// the ceiling; counting the transmission keeps a radio with a long wake-up from starting an
/// attempt it cannot finish in time. At the default 400 ms window three attempts with the retry gap
/// to a mains device still fit (~2.3 s); an exchange the target challenges does not always (ADR 0073).
/// A low-power target keeps its three wake-up attempts whatever they cost: its plan is bounded by
/// their count, not by this budget (ADR 0095). A request to a
/// mains device that makes several attempts with no gap listens EXCHANGE_EARLY_RESPONSE_WAIT_MS on
/// all but the last and fits nine (decisions::attempt_plan(), ADR 0075).
static constexpr uint16_t EXCHANGE_TOTAL_BUDGET_MS = 2500;

/// One-way (1W) transmit cadence.
///
/// A 1W command is fire-and-forget: nothing replies, so there is no acknowledgement to retry on
/// and no way to learn a frame was missed. Repetition *is* the reliability mechanism — real
/// remotes send the same frame four times, and a receiving device treats the set as one command
/// because all four carry the same sequence. The copy count is a protocol value shared by every 1W
/// transmitter, not radio tuning: it does not vary by chip and must not be moved into a driver or
/// a TuningConfig field.
///
/// There is no deliberate wait between the copies: a real remote sends them back to back, 4 to 7 ms
/// apart (tests/corpus/captures/oneway/somfy_smoove_oneway_short_press_on_air.yaml), and each copy
/// of this project's burst follows the previous one after only the channel check of the transmit
/// path (ADR 0096) and the radio's transmit setup: 6 to 13 ms on air, measured with an SDR on an SX1276
/// (about 7 ms), two SX1262 and an LR1121 board (about 10 ms) (ADR 0121).
///
/// The burst duration — see send_burst()'s doxygen (oneway_transmitter.h) for what it decomposes
/// into per power class — is what ONEWAY_QUIET_PERIOD_MS (oneway_receiver.h) is sized against when
/// it holds background polls back during 1W activity.
static constexpr uint8_t ONEWAY_BURST_REPEATS = 4;  ///< Copies of each 1W command sent per press.

/// How long a status reply that named the rain sensor as the last commander stays usable as
/// evidence that rain protection is active (see decisions::is_rain_limited(), rule b). It is the
/// memory for recognising a *clamped* position command: while it is fresh, a stopped device that
/// ended up somewhere other than the commanded target is labelled as limited by rain. Too short,
/// and a long shower is no longer recognised for the second and later `open` attempts; too long,
/// and an unrelated clamp (end stop, obstacle, another protection) after the rain has stopped is
/// mislabelled. A first estimate: the window's own rain-limitation timer is not known, so this
/// is 2 hours.
static constexpr uint32_t RAIN_EVIDENCE_HOLD_MS = 2UL * 60UL * 60UL * 1000UL;

/// Listen-before-talk (LBT) parameters of the senders that keep a fixed channel: discovery and other
/// broadcasts. Before such a frame that opens a session (START set) the
/// radio checks that the channel RSSI is below the threshold; on a busy channel the frame is
/// deferred by LBT_RETRY_DELAY_MS up to LBT_MAX_RETRIES times, then sent anyway. A frame without
/// START answers within a session and is sent at once, unchecked. The exchange engine's requests
/// use the channel access below instead, and so do the frames that open a pairing or key-pull session
/// (ADR 0096, ADR 0133).
///
/// The limit at or above which a reading makes a channel busy, for these senders and for the exchange
/// engine's requests alike, is learned per board (decisions::busy_limit_dbm()): the board's own quiet
/// level plus QUIET_LEVEL_MARGIN_DB, held between BUSY_LIMIT_FLOOR_DBM and BUSY_LIMIT_CEILING_DBM.
/// A fixed `lbt_rssi_threshold_dbm` replaces it. Boards differ in how much background noise their
/// receiver reads: one board reads -88 to -90 dBm on every channel (issue #228), so a fixed -90 dBm
/// finds no free channel on it, while four bench boards idle between -123 and -108 dBm (ADR 0096).
///
/// CHANNEL_LIMIT_UNTIL_QUIET_LEVEL_DBM is the 868 MHz band's limit before every channel has enough
/// readings (IO_868_BAND; a radio on another band gives its own through RadioDriver::band()): above
/// the noisiest board reported so far, so a board that has not learned yet still finds a free channel.
static constexpr int16_t CHANNEL_LIMIT_UNTIL_QUIET_LEVEL_DBM = -85;
/// The learned limit never goes below this: a quiet board judges a channel busy from -90 dBm on.
static constexpr int16_t BUSY_LIMIT_FLOOR_DBM = -90;
/// The learned limit never goes above this: weakest own device frame seen on the bench was -70 dBm,
/// so a limit this far below it still holds back for a nearby transmitter.
static constexpr int16_t BUSY_LIMIT_CEILING_DBM = -75;
/// Distance of the learned limit above the quiet level (the median of single idle readings). It
/// covers the 4 to 5 dB by which the highest of five readings, which is what a request's channel check
/// compares, sits above that median on all four bench boards (QUIET_LEVEL_BURST_OFFSET_DB), plus
/// headroom for the board whose readings scatter most (ADR 0096).
static constexpr int16_t QUIET_LEVEL_MARGIN_DB = 19;
/// How far the highest of a check's five readings typically sits above the quiet level (see above).
static constexpr int16_t QUIET_LEVEL_BURST_OFFSET_DB = 4;
/// Headroom between the typical highest-of-five reading and BUSY_LIMIT_CEILING_DBM below which a
/// board's quiet level is reported (a warning, once per boot): with less, ordinary noise reaches the
/// limit and the board struggles to find a free channel.
static constexpr int16_t QUIET_LEVEL_WARN_HEADROOM_DB = 10;
/// A learned limit is logged when it is first known and when it moves by at least this much.
static constexpr int16_t BUSY_LIMIT_LOG_STEP_DB = 3;
/// One idle reading is taken at every this-many-th idle hop, about 12 readings a second per channel
/// at HOP_TIME_US, rare enough to leave the idle hop as it is.
static constexpr uint8_t QUIET_LEVEL_READING_EVERY_N_HOPS = 10;
/// A channel's quiet level is known once it has this many readings: about 16 s of
/// uninterrupted idle listening. Exchanges stop the idle hop, so after a boot it takes longer.
static constexpr uint16_t QUIET_LEVEL_MIN_READINGS = 200;
/// When a channel's readings reach this count they are all halved, so the quiet level follows a
/// change of the board's surroundings within a few minutes.
static constexpr uint16_t QUIET_LEVEL_HALVING_READINGS = 4096;
static constexpr uint8_t LBT_MAX_RETRIES = 5;     ///< Max carrier-sense attempts before TX anyway
static constexpr uint8_t LBT_RETRY_DELAY_MS = 5;  ///< Backoff between LBT checks

/// Channel access of a request from the exchange engine (ADR 0096): the checks of one attempt end
/// after this long, and the attempt then ends as "channel busy" instead of sending. The limits are
/// this project's design choice, sized from a remote's wake-up holding channel 2 for at least
/// 450 ms (issue #209): an ordinary request moves to another channel and needs far less; a request
/// with the low-power flag stays on channel 2 and waits the remote out.
static constexpr uint32_t CHANNEL_ACCESS_BUDGET_MS = 100;
static constexpr uint32_t LOW_POWER_CHANNEL_ACCESS_BUDGET_MS = 600;  ///< Same, for a low-power request.

/// One channel check is up to this many RSSI readings; one reading at or above the threshold makes
/// the channel busy. The last reading is the radio's own, taken right before the first symbol.
static constexpr uint8_t CHANNEL_CHECK_READINGS = 5;
/// Gap between the readings of one check, in milliseconds.
static constexpr uint32_t CHANNEL_CHECK_READING_GAP_MS = 1;
/// Time one free channel check takes before the send, in milliseconds: the gaps between its readings.
static constexpr uint32_t CHANNEL_CHECK_TIME_MS = CHANNEL_CHECK_READING_GAP_MS * (CHANNEL_CHECK_READINGS - 1);

/// Canonical defaults for the chip-neutral runtime-tunable pairing/discovery parameters.
///
/// These are the single source of truth for the diagnostics tuning layer: `TuningConfig`
/// initializes its fields from them, and the ESPHome YAML schema falls back to them when a
/// key is omitted. Adjust a value here and both the compiled default and the documented
/// YAML default follow. Chip-specific tuning defaults live in tuning_config.h instead.
/// See @ref hioc_tuning.
static constexpr uint16_t PAIRING_DISCOVERY_WAIT_MS = 2000;  ///< Wait window after sending each discovery command.
static constexpr uint16_t PAIRING_DISCOVERY_INITIAL_DWELL_MS = 300;  ///< Dwell on CH2 before discovery hopping begins.
static constexpr uint8_t PAIRING_KEY_EXCHANGE_RETRIES = 3;  ///< Retries for the authenticated key-exchange phase.

/// Default for `TuningConfig::pairing_key_init_delay_ms` — pause after the discover-confirm step
/// (whether it was ACKed, refused, or silent) and before CMD_KEY_INIT (0x31). No capture
/// precedent for 300 ms specifically: real hubs take several seconds longer here, and appear to
/// spend that time re-broadcasting 0x28 to look for more devices, which this project's
/// single-device discovery phase has no equivalent of. 300 ms is the short end: a Somfy Izymo
/// dimmer pairs with both 300 ms and 5000 ms here, so the default keeps pairing fast, and
/// `pairing_key_init_delay_ms` can lengthen it for a device that needs a later 0x31.
static constexpr uint16_t PAIRING_KEY_INIT_DELAY_MS = 300;

// ============================================================================
// Data transport reads (CMD_TRANSFER_OPEN .. CMD_UNKNOWN4A_RESP)
// ============================================================================

/// Pause before each request of a transfer read after the first, counted from the device's last answer. An RS100
/// Solar io missed every block request sent right after its previous answer and answered every re-send, which left
/// about 650 ms after that answer (issue #156). Waiting that long first saves one long-preamble transmission per
/// request. The `read_object` probe and the queued transfer reader both use it, and a recipe can wait longer before
/// its opens (TransferRecipe::open_gap_ms) and set its own pause before its blocks and close
/// (TransferRecipe::block_gap_ms).
static constexpr uint32_t TRANSFER_STEP_GAP_MS = 650;
/// Open gap of an Atlantic boiler's gas-counter recipe: the appliance answers the data open with its no-value
/// sentinel (`81 FF FF`) when opened within 1500 ms of the prepare open, and answers the counter at 2500 ms.
static constexpr uint32_t TRANSFER_BOILER_COUNTER_OPEN_GAP_MS = 2500;
/// Re-check delay of a transfer step that found the radio held by other hub work (a command, pairing, a key
/// extraction, a one-way burst).
static constexpr uint32_t TRANSFER_RADIO_HELD_RETRY_MS = 100;
/// Quiet time a transfer read needs after the last data-transport frame of another controller to the same device.
/// A heat pump serves one transfer at a time and keeps the handle of an opened one until it is closed: a transfer
/// of ours open beside a gateway's or a thermostat's makes the device answer them late or refuse them, and the
/// other controller then repeats its request. A gateway session reads about 35 entries with gaps under a second;
/// its periodic reads take a few seconds, and a thermostat's write a second or two about every 93 s (issue #244).
static constexpr uint32_t TRANSFER_FOREIGN_QUIET_MS = 15000;
/// Re-check delay of a queued transfer read that is waiting for TRANSFER_FOREIGN_QUIET_MS to pass.
static constexpr uint32_t TRANSFER_FOREIGN_RETRY_MS = 1000;
/// Quiet time a user's command needs on a unit whose commands wait (device_feature::COMMANDS_WAIT_FOR_TRANSPORT), in
/// place of TRANSFER_FOREIGN_QUIET_MS; also the pause after such a command was turned away. On a ducted air
/// conditioner with a thermostat in every room, more than 85 % of the time was within 15 s of a foreign frame while
/// somebody used a thermostat, the unit turned other controllers away 17 times and each got through within 1.2 s
/// (issue #339).
static constexpr uint32_t TRANSFER_COMMAND_QUIET_MS = 1500;
/// How long such a command waits for a busy data transport, from the moment it first had to, before the hub gives up.
static constexpr uint32_t TRANSFER_COMMAND_WAIT_MS = 10000;

}  // namespace home_io_control
}  // namespace esphome
