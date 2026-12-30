#pragma once

/// @file heater_controller.h
/// @brief Heating and hot water: the register heater's writes and reads, the water heater's reads and writes.
/// @ingroup hioc_hub
///
/// HeaterController owns every frame the hub sends to a heater or a water heater: the register heater's
/// CMD_WRITE_PRIVATE writes and register reads (ADR 0054), the level and temperature heaters' EXECUTEs, the
/// water heater's target, mode, boost and away writes with their read-backs, and the regular polls of all of
/// them. IOHomeControlComponent owns one instance, forwards the entities' and the `heating_control` action's
/// calls to it and hands a heater's regular poll to it (ADR 0083). The decoding of a heater's or water
/// heater's status answer is the stateless pair of functions at the end of this header.
///
/// The class reaches the hub through HeaterControllerHub, a handful of injected calls, and includes no
/// hub header. Unlike DiagnosticProbes (ADR 0072), one of those calls, HeaterControllerHub::status_read,
/// reaches the hub's status decoder: a water heater's status answer is an ordinary status reply.
///
/// The single-register reads (read_private_register(), read_dhw_reading(),
/// read_dhw_status()), schedule_poll(), check_heater_model() and check_heater_clock() are steps of the polls and
/// writes; the hub calls none of them. They are public so that their gates, timer keying and bounded runs are tested on
/// their own.

#include "device_registry.h"
#include "exchange_engine.h"
#include "heater_write_request.h"
#include "hub_hooks.h"
#include "device_readings.h"
#include "device_dhw.h"
#include "proto_frame.h"
#include "device_heater_clock.h"
#include "device_heating.h"
#include "device_heating_profiles.h"
#include "proto_private_registers.h"
#include "status_poll_policy.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace esphome {
namespace home_io_control {

class RadioDriver;

/// @brief Which of the hub's execute funnels runs a heater's EXECUTE.
enum class HeaterExecuteKind : uint8_t {
  WITH_ROLLBACK,  ///< The cover-shaped funnel: a failed command also withdraws the entity's optimistic prediction.
  TRY,            ///< The bare operation: no prediction to withdraw (a water heater never moves).
};

/// Guard of an execute operation: true for a device the operation may be sent to.
using HeaterExecuteAcceptsFn = std::function<bool(const IoDevice &)>;
/// Builds an execute operation's request frame for a device; false when the frame cannot be built.
using HeaterExecuteBuildFn = std::function<bool(IoFrame &, const IoDevice &)>;

/// @brief How a heater's register exchange (HeaterControllerHub::exchange) ended.
enum class HeaterExchangeResult : uint8_t {
  REPLY,     ///< The device answered with a reply frame, now in the response.
  NO_REPLY,  ///< The exchange brought no reply frame: silence, an unconfirmed acceptance, an error reply, or an
             ///< exchange the hub refused (a fault of the hub, logged there).
};

/// @brief The hub capabilities a HeaterController needs, injected by the hub in its initializer list.
struct HeaterControllerHub {
  /// Runs one authenticated exchange on the command channel with the shared exchange bookkeeping
  /// (exchange counters, link health of a failed ending, result code of an error reply, device event
  /// reports) and no poll backoff. HeaterExchangeResult::REPLY only when the device answered with a reply frame in
  /// `response`.
  std::function<HeaterExchangeResult(const std::string &device_id, const IoFrame &request, IoFrame &response,
                                     uint8_t max_tries)>
      exchange;
  /// Runs one EXECUTE through the hub's execute funnel (gate, "Sending ..." log, exchange, settle poll)
  /// and returns how it ended: ACCEPTED, NOT_ACKNOWLEDGED when a frame went out and the device did not accept it, or
  /// NOT_SENT when the hub sent nothing: an unknown device, a guard rejection or a frame that cannot be built
  /// (decisions::heater_step_result_of()).
  std::function<HeaterWriteStepResult(const std::string &device_id, const char *action,
                                      const HeaterExecuteAcceptsFn &accepts, const char *rejection_profile,
                                      const HeaterExecuteBuildFn &build, HeaterExecuteKind kind)>
      execute;
  /// Sends a status request and folds the answer into the device record through the hub's status decoder.
  /// True when the device answered.
  std::function<bool(const std::string &device_id, const IoFrame &request, uint32_t retry_after_fail_ms,
                     uint8_t max_tries)>
      status_read;
  /// Schedules the retry of a failed poll on the hub's backoff ladder (StatusPollPolicy::on_exchange_failed()
  /// and its log line); `auth_like` is true when the failed exchange saw a 0x3C challenge.
  std::function<void(const std::string &device_id, bool auth_like)> poll_backoff;
  /// The hub's wall clock in local time, from the time source the YAML names (`time_id:`), or nothing while there is no
  /// time source or its time is not valid yet. An empty function is the same as one that returns nothing. The one
  /// seam through which the controller learns the time (ADR 0144); only a heater that asked for its clock reads it.
  std::function<std::optional<HeaterClock>()> wall_clock;
  NumericTimeoutFn set_timeout_by_id;  ///< Arms a numeric, replace-on-same-id timer on the hub's scheduler.
  std::function<void(const std::string &device_id)> queue_status_request;  ///< Queues a status poll of a device.
  /// Runs one recorded exchange of a data-transport request, the way the transfer reader does (RecordedExchangeFn):
  /// the requests of a data-object write (ADR 0152). Empty in a hub with no data transport: a write of a data-object
  /// entry is then not sent.
  RecordedExchangeFn transfer_exchange;
  /// True while a write to the device's data transport must not start: a read of it is open, or another controller used
  /// it within the quiet time of the device's kind (TransferReader::device_in_use(), decisions::transport_quiet_ms(),
  /// ADR 0152 and ADR 0178). An empty function says no.
  std::function<bool(const std::string &device_id)> transfer_device_in_use;
  /// Queues the scheduled read of a data-object reading of a device, now (the read-back of a write). With @p twice, the
  /// next read to reach the entry is discarded and read again. False when the device has no schedule for the reading
  /// or the read cannot be queued. Empty: a data-object reading is not read back.
  std::function<bool(const std::string &device_id, ReadingRef reading, bool twice)> read_data_object;
};

/// @brief How the exchange of a heating frame ended (HeaterController::exchange_heating_()).
enum class HeatingExchangeEnd : uint8_t {
  ACKNOWLEDGED,      ///< The device answered with CMD_WRITE_PRIVATE_ACK.
  NOT_ACKNOWLEDGED,  ///< The exchange ran and the device sent no acknowledgement (silence or another reply).
};

/// @brief Whether a register read is held to the rule that a value counts once it is shown not to repeat the previous
/// answer (ADR 0104).
enum class ReadJudging : uint8_t {
  JUDGED,     ///< A poll, an action or a check: the answer goes through the rule.
  READ_BACK,  ///< The read-back of a register that was just written: the reply follows the write and is not judged.
};

/// @brief Sends the frames of heaters and water heaters and decodes their register answers.
///
/// Non-copyable: it holds references into hub members.
/// @ingroup hioc_hub
class HeaterController {
 public:
  /// @brief Who notifies the entities of an acknowledged register reply: the exchange itself, or the caller once it
  /// has stored what the reply holds, so that one read notifies once.
  enum class AckNotify : uint8_t {
    NOW,        ///< The exchange notifies as soon as the reply is in.
    BY_CALLER,  ///< The caller notifies a reply that echoes the register once it has stored what the reply holds.
  };

  /// @brief How loudly the exchange reports that the device did not acknowledge.
  enum class MissLog : uint8_t {
    WARN,   ///< As a warning: the caller reports nothing itself.
    DEBUG,  ///< At DEBUG: the caller decides whether the miss deserves a warning.
  };

  /// @param node_id      Controller 3-byte node ID, owned by the hub.
  /// @param initialized  Pointer to the hub's initialized flag.
  /// @param radio        Pointer to the hub's radio pointer (read per call, so a later assignment is seen).
  /// @param registry     Device registry for device lookups and entity notification.
  /// @param poll_policy  The status poll ladder and the tracking window a poll runs in.
  /// @param engine       Shared exchange engine, read for its debug snapshot only.
  /// @param hub          The injected hub calls.
  HeaterController(const uint8_t *node_id, const bool *initialized, RadioDriver *const *radio, DeviceRegistry &registry,
                   StatusPollPolicy &poll_policy, ExchangeEngine &engine, HeaterControllerHub hub);

  HeaterController(const HeaterController &) = delete;
  HeaterController &operator=(const HeaterController &) = delete;

  // === Regular polls ===

  /// @brief Is the device's regular poll a heater poll: a register heater, a water heater or a heater read
  /// with the ordinary status read.
  /// @param dev The device record.
  /// @return true when poll() runs the device's poll.
  [[nodiscard]] static bool polls(const IoDevice &dev);

  /// @brief Run one regular poll of a heater or water heater and arm the next one.
  ///
  /// The body depends on the device: a register heater reads the registers its reading rows select
  /// (every-poll ones stopping at the first failure, then the programme's temperature in force, the readings that
  /// may miss, the asked ones and the ones read until they hold a value; device_poll_reads()), and on a kind with model
  /// rows the one-off model check once it has answered a read; a water heater reads its status (target, capabilities,
  /// boost and away), then its water temperature, mode, heating state, boost and away duration and energy registers,
  /// then its brand until it has been read once; any other heater is polled with the generic status read. A register or
  /// water heater failure moves the retry onto the StatusPollPolicy ladder; a status-read heater leaves that to the
  /// status read itself. Whatever the poll finds, or whether it could run at all (the hub is not initialised yet), the
  /// next regular poll is armed one interval out (the device's `status_poll_interval`, else
  /// HEATING_POLL_DEFAULT_INTERVAL_MS, see heater_poll_interval_ms()). A device that is not registered
  /// arms no timer. Called by the hub's request_device_status_() for a device polls() accepts.
  /// @param device_id Target device ID (hex string).
  /// @return true when every read of the poll was answered; false when it could not run.
  bool poll(const std::string &device_id);

  /// @brief The one-off model check of a heater kind that has model rows (device_offers_models()).
  ///
  /// Reads the model name (register 0x0119, through read_model_name_register_()) and logs it at INFO, and compares
  /// whether the towel-dryer mode register (0x0136) holds a value with the declared `io_model:`
  /// (decisions::classify_heater_model_hint()), logging a WARN when they disagree. Nothing it finds changes behaviour.
  /// Done once both reads were answered, or after decisions::HEATER_MODEL_CHECK_MAX_RUNS runs. A step of the register
  /// poll; public so its bounded-run contract is tested on its own.
  /// @param device_id Target device ID.
  /// @param max_tries Transmit-attempt cap of each read (the poll's).
  void check_heater_model(const std::string &device_id, uint8_t max_tries);

  /// @brief Keep a heater's clock in step with the hub's wall clock, or show how far it is off, for a heater that
  /// asked for it (enable_clock_sync(), enable_clock_difference()): the clock step of the register poll (ADR 0144,
  /// ADR 0164).
  /// @details Sends nothing unless all of these hold: the heater asked, its record has a readable clock
  ///          (readable_clock_kind(): device_feature::HEATER_CLOCK or device_feature::HOT_WATER_READABLE_CLOCK), the
  ///          hub has a valid time, the heater has not been found without a clock, and the next check is due (the
  ///          first poll that answered, then once an hour). A heater that asked only to set its clock is not read
  ///          after a write that did not hold or after a clock that does not stay set; a heater whose difference is
  ///          shown is read on, and never written unless it asked to set too. The step reads the clock register of the
  ///          kind (0x010F on a radiator, 0x000F on a water heater, whose weekday byte may be 0xFF and is then left out
  ///          of the comparison). A shown difference is kept on the record (IoDevice::clock_difference_s) from every
  ///          read, the read-back of a write included, and cleared while the hub has no valid time and when the heater
  ///          turns out to have no clock. An answer without
  ///          value bytes, of another length than eight, or one that decisions_registers.h calls a copy of the previous
  ///          reply, means the heater has no clock: it is logged once at INFO and the heater is left alone for the
  ///          boot. A missing or unsettled answer changes nothing and is asked again at the next poll. A clock within
  ///          decisions::HEATER_CLOCK_TOLERANCE_S of the hub's time and with the weekday of its own date is left alone
  ///          (DEBUG log); any other is written with the hub's local time, to the nearest whole minute where
  ///          ReadableClockKind::set_to_whole_minute says so, then read back, which must be within
  ///          decisions::HEATER_CLOCK_CONFIRM_TOLERANCE_S plus what that rounding moved it. A write the heater does
  ///          not acknowledge, or a read-back that is off or silent, is logged once at WARN and the heater is sent no
  ///          further clock frame in this boot.
  ///          The same holds for a clock that is off again after decisions::HEATER_CLOCK_MAX_SETS_IN_A_ROW checks in
  ///          a row each set it and saw the write hold: it is not written again, with one WARN.
  ///          The write arms no post-write poll, and the step has no return value: it never fails the poll it runs
  ///          in.
  ///          An electric storage water heater with device_feature::HOT_WATER_CLOCK holds its clock in register 0x000F,
  ///          which reads back empty, so for it the step reads nothing: when due (the first poll that answered with a
  ///          valid hub time, then once an hour) it writes the hub's local time and counts the heater's acknowledgement
  ///          as the only confirmation. A write that is not acknowledged logs a WARN and is sent again at the next
  ///          poll; nothing stops the writes for the boot (ADR 0162). It runs as the last step of the water heater's
  ///          poll.
  /// \todo Experimental except on the heaters that were shown to take the hub's write: a Thermor Allure 3 G (issue
  ///       #285), a Calypso Split V2 (issue #308) and a Thermor Malicio (ADR 0162).
  /// @param device_id Target device ID.
  /// @param max_tries Transmit-attempt cap of the first read (the poll's); the write and its read-back use the full
  ///        retry budget.
  void check_heater_clock(const std::string &device_id, uint8_t max_tries);

  /// @brief The heating slots step of the water heater's poll (ADR 0168): read the register once per poll for a heater
  /// that asked, and say once when it has none or answers no slots.
  /// @details A heater that answers without the register is logged once at INFO and not asked again in this boot. An
  ///          answer that is no slots is logged once at WARN and asked again at the next poll. A missed read changes
  ///          nothing. No result: whatever it finds, the poll ends as it would without it.
  /// @param device_id Target device ID.
  /// @param max_tries Transmit-attempt cap.
  void poll_heating_slots(const std::string &device_id, uint8_t max_tries);

  /// @brief Mark a heater as one whose clock the hub keeps in step (YAML `sync_clock: true`).
  /// @details Only a device whose record has a readable clock (device_feature::HEATER_CLOCK or
  ///          device_feature::HOT_WATER_READABLE_CLOCK) or device_feature::HOT_WATER_CLOCK is marked; for any other
  ///          nothing changes.
  ///          Sends nothing. A heater that was never marked is never read or written by check_heater_clock().
  /// @param device_id Target device ID.
  void enable_clock_sync(const std::string &device_id);

  /// @brief Mark a heater as one whose clock difference is shown (YAML `clock_difference:`, ADR 0164): its clock is
  /// read once an hour and the distance to the hub's time kept on its record. Never writes by itself.
  /// @details Only a device whose record has a readable clock is marked; for any other nothing changes. Sends nothing.
  /// @param device_id Target device ID.
  void enable_clock_difference(const std::string &device_id);

  /// @brief Mark a water heater as one whose heating slots are read (YAML `heating_slots:`, ADR 0168).
  /// @details Only a device whose record has device_feature::HOT_WATER_HEATING_PROGRAM is marked; for any other nothing
  ///          changes. Sends nothing. A heater that was never marked has register 0x000B neither read nor written.
  /// @param device_id Target device ID.
  void enable_heating_slots(const std::string &device_id);

  /// @brief Mark an electric water heater whose model name a text sensor shows: its poll reads the name once
  ///        (read_model_name_()). Sends nothing; a heater without HOT_WATER_REGISTERS_GUELMA is not marked.
  /// @param device_id Target device ID.
  void enable_model_name(const std::string &device_id);

  // === Register heater ===

  /// @brief Run one heating function on the heater's private register protocol (CMD_WRITE_PRIVATE
  /// 0x20): a write for a settable register, a read for a read-only one (PAIRED_DEVICES, SETPOINT_BLOCK).
  ///
  /// The `heating_control` hub action and the queued writes (run_write()) reach this; together with
  /// read_heating_register() it is the only place register heating frames are built and sent.
  ///
  /// Flow: registry lookup -> device_uses_heating_registers() gate (rejected via
  /// detail::log_rejected_operation()) -> encode_heating_payload() -> create_write_private() (with the
  /// device's `low_power` flag) -> exchange(). It is deliberately not routed through the status read
  /// or the execute funnel: those are cover- and position-shaped (status decode, poll backoff), and a
  /// register ack carries no state to decode (ADR 0083). A CMD_WRITE_PRIVATE_ACK (0x21) reply is success;
  /// anything else (including CMD_ERROR_RESP) is failure. The exchange keeps the bookkeeping every
  /// exchange shares (Last Contact, Exchange Failures, Last Result Code, device event reports; ADR 0082).
  /// A caller that wants the value the heater now holds reads it back with read_heating_register().
  /// An acknowledged write also moves the heater's next poll to HEATING_POST_WRITE_POLL_DELAY_MS from
  /// now, so the regulator state (heating / idle) follows the change.
  /// @param device_id Target device ID (hex string).
  /// @param fn Heating function to send.
  /// @param value Function-specific value (degrees C, a HeatingMode as float, 0/1, or ignored), see
  ///        encode_heating_payload().
  /// @return ACCEPTED when the device answered with CMD_WRITE_PRIVATE_ACK; NOT_ACKNOWLEDGED when the frame went out
  ///         and no acknowledgement came; NOT_SENT when nothing went out: the device is not known to the hub or the hub
  ///         is not set up, the device does not take the register, the register's limit is not reported yet, the
  ///         register's rule refuses the value, or the frame could not be built. Every NOT_SENT is logged once, here,
  ///         so a caller adds no line for it.
  HeaterWriteStepResult send_heating_command(const std::string &device_id, DeviceRegister fn, float value);

  /// @brief Set the heating level of a heater that is commanded with levels (the plain electrical heater).
  ///
  /// An EXECUTE through the hub's execute funnel (create_execute_heating_level()); the settle poll that
  /// follows reads the level back with the ordinary status read, and the climate entity shows that
  /// reading when the status carries one. Confirmed for every level but Boost on a Thermor pilot-wire
  /// interface (issue #228), whose status carries no level.
  /// \todo The Boost level and a level read-back are unconfirmed on hardware.
  /// @param device_id Target device ID (hex string).
  /// @param level Heating level low byte (heating_level::*).
  /// @return ACCEPTED when the device accepted the command; NOT_ACKNOWLEDGED when it went out and was not accepted;
  ///         NOT_SENT when the hub sent nothing (the guard or the frame refused it; logged there).
  HeaterWriteStepResult set_heating_level(const std::string &device_id, uint8_t level);

  /// @brief Command a heater that carries a temperature or an alias in its main parameter (the heating
  /// temperature interface and the heat pump).
  ///
  /// A main-parameter-only EXECUTE, or one that also carries functional parameter 9 or 16 when the
  /// profile sends mode flags, through the hub's execute funnel; the settle poll that follows reads the
  /// state back with the ordinary status read.
  /// \todo Experimental: unconfirmed on hardware.
  /// @param device_id Target device ID (hex string).
  /// @param main_parameter The 16-bit main parameter (encode_temperature_main_parameter() or an alias).
  /// @param fp The functional parameter that accompanies it, if any (kind NONE sends a
  ///        main-parameter-only EXECUTE).
  /// @return As set_heating_level().
  HeaterWriteStepResult set_heating_temperature(const std::string &device_id, uint16_t main_parameter,
                                                const HeatingFp &fp);

  /// @brief Send a planned climate write (plan_heating_write()) and read the register back: the write and read-back
  /// of a climate step of run_write().
  ///
  /// Dispatches to send_heating_command(), set_heating_level() or set_heating_temperature() by the plan's
  /// kind. When the device accepted, `on_accepted` runs first, then the plan's register is read back
  /// (EXCHANGE_RETRY_COUNT tries), so the caller has applied the commanded state before the read-back
  /// notifies it. A refused plan or a rejected write sends no read-back and runs no hook. A failed
  /// read-back is already logged by read_heating_register(); the next poll finds the register again. A
  /// temporary override (HeatingWritePlan::temporary_override) whose read-back differs from the request,
  /// or answers without a value, is logged as a warning naming the device and the values; nothing else is
  /// written. An unacknowledged write changes nothing.
  /// @param device_id Target device ID (hex string).
  /// @param plan The plan; one with no write (HeatingWritePlan::is_write()) is not sent.
  /// @param on_accepted Called once after an accepted write; may be empty.
  /// @return ACCEPTED when the device accepted the write. A register plan reports what send_heating_command() does, a
  ///         level or temperature plan what set_heating_level() or set_heating_temperature() does: NOT_ACKNOWLEDGED
  ///         when the frame went out unanswered, NOT_SENT when the plan refused it (logged there). A plan that holds no
  ///         write is NOT_SENT.
  /// @note Public so that its gates and its read-back are tested on their own, like the other steps of a write; the
  ///       hub calls only run_write().
  HeaterWriteStepResult execute_heating_plan(const std::string &device_id, const HeatingWritePlan &plan,
                                             const std::function<void()> &on_accepted);

  /// @brief Ask a heater with a programme what it runs, as the first step of a climate target (run_write()).
  /// @details Reads the mode (EXCHANGE_RETRY_COUNT tries, the poll's read), then, while the mode shows the
  ///          programme on a profile with a timed-run register of its own, that register
  ///          (timed_run_register()), then the temperature in force while the heater has not answered it yet in
  ///          this boot (InForceSupport::UNKNOWN) and the programme runs. Every reading updates the
  ///          device record and notifies the card, so the card shows what the write that follows is planned
  ///          from. Stops at the first register that gets no reply or an answer without a value.
  ///
  ///          A heater that takes the override in an eco period only
  ///          (HeatingProgrammePeriod::override_in_eco_only, ADR 0094) is then asked for its period while the
  ///          programme runs and the temperature in force is reported, from its profile's PeriodSource. A
  ///          STATUS_LEVEL heater is asked for its heating level by a status read; the stored level is forgotten
  ///          first, so the level in the record afterwards is the one this read returned or none. A REGISTERS heater
  ///          is asked for the override, the temperature in force and the comfort setpoint, which go to
  ///          `registers`. The plan refuses a target without a period (HeatingRefusal::PERIOD_UNKNOWN). Like the
  ///          temperature in force, a silent period read does not make this return false.
  /// @param device_id Target device ID.
  /// @param[out] registers The registers a REGISTERS period was worked out from; nullptr when the caller wants none.
  /// @return true when the mode, and the timed run where it matters, were answered with a value. false when
  ///         the heater did not say, and for a device without a programme period (nothing is read). The
  ///         temperature in force does not count: a silent heater leaves it UNKNOWN, which the plan refuses
  ///         (HeatingRefusal::IN_FORCE_UNKNOWN).
  /// @note Public for the same reason as execute_heating_plan().
  bool read_programme_state(const std::string &device_id, ProgrammeRegisterReads *registers = nullptr);

  /// @brief Set the temperature encoding range of a heater that carries a temperature in its main
  /// parameter (YAML `min_temperature:` / `max_temperature:`).
  /// @param device_id Target device ID.
  /// @param min_c Lower end of the range in degrees Celsius.
  /// @param max_c Upper end; must exceed `min_c`.
  void set_device_temperature_range(const std::string &device_id, float min_c, float max_c);

  /// @brief Keep the length the user set for a timed run in the device record (IoDevice::run_lengths).
  /// @details The length is written to the run's time-left register right after run_write() starts the run through a
  ///          preset that names @p reading (HeatingPresetEntry::run_length), see run_climate_step_(), or right before
  ///          write_value() starts it through a row that names it (ValueWrite::run_length). Sends nothing.
  /// @param device_id Target device ID; an unknown device is ignored.
  /// @param reading The run-length reading that a preset of the device's profile or a row of the device names; any
  ///        other is ignored.
  /// @param length The length, in the unit of the reading.
  void set_run_length(const std::string &device_id, ReadingRef reading, float length);

  /// @brief Have every poll of a heater read the registers of one more reading (an entity the YAML declared for it).
  /// @details Only a reading whose capability the device has and that is read when asked (or derived from such
  ///          readings); for any other the device keeps its poll as it is. Sends nothing.
  /// @param device_id Target device ID.
  /// @param reading The reading; its registers (reading_polled_registers()) are read at every poll.
  void enable_device_reading(const std::string &device_id, DeviceReading reading);

  /// @brief Read one register of a heater and keep the decoded value in the reading that is the register
  /// (IoDevice::reading_values).
  ///
  /// Same gate as send_heating_command(); the read itself is read_private_register(). A reply that
  /// decodes (decode_heating_reply()) updates the device record and notifies the entity callbacks once, after the
  /// store, so what an entity shows is what the heater reported. A reply without a value, or for another register, is
  /// notified once too, for the link health it carries.
  /// @param device_id Target device ID (hex string).
  /// @param fn Register to read; must be readable (see device_register_is_readable()).
  /// @param[out] value_out Decoded value (NaN for a room-temperature sensor fault); pass nullptr when
  ///        only the stored reading is wanted.
  /// @param max_tries Transmit-attempt cap: EXCHANGE_RETRY_COUNT for a read the user waits on (the
  ///        action, the read-back of a write), the scheduled-poll band for the background poll.
  /// @param judging JUDGED (the default) holds the answer to the rule of read_and_store_heating_register_();
  ///        READ_BACK for the read of a register that was just written.
  /// @return true only if the device answered, the reply decoded to a value for `fn` and the value is not a repeat of
  ///         the heater's previous answer.
  bool read_heating_register(const std::string &device_id, DeviceRegister fn, float *value_out, uint8_t max_tries,
                             ReadJudging judging = ReadJudging::JUDGED);

  /// @brief Read one private register raw: build the read request, run the exchange and check that the
  /// reply echoes the register.
  ///
  /// The one place a register read is framed and sent; read_heating_register() decodes on top of it, and
  /// the reads no DeviceRegister describes (a model name in ASCII, "is there a value at all") use it
  /// directly. Gated by device_accepts_register_probe(); the request is built by
  /// encode_private_register_read(), which cannot produce a write.
  /// @param device_id Target device ID.
  /// @param reg_hi High byte of the register.
  /// @param reg_lo Low byte of the register.
  /// @param label What is read, for the log ("model_name").
  /// @param[out] response The reply; its value bytes start at PRIVATE_REGISTER_VALUE_OFFSET (none for a
  ///        register the device does not hold). Every reply that echoes the register is remembered as the device's
  ///        last register reply, which judge_register_answer_() compares the next answer with.
  /// @param max_tries Transmit-attempt cap.
  /// @param notify Who notifies the entities of an acknowledged reply that echoes the register: this read
  ///        (AckNotify::NOW), or the caller once it has stored what the reply holds (AckNotify::BY_CALLER), so one read
  ///        notifies once. Every other reply is notified here either way.
  /// @return true when the device answered with the register's echo.
  bool read_private_register(const std::string &device_id, uint8_t reg_hi, uint8_t reg_lo, const char *label,
                             IoFrame &response, uint8_t max_tries, AckNotify notify = AckNotify::NOW);

  /// @brief Arm the heater's regular-cadence poll timer (run by poll() and moved by an acknowledged write).
  ///
  /// Own timer id (decisions::heating_poll_timer_id()), so a remote-activity poll scheduled for the same
  /// device never replaces it. The callback queues a status poll through HeaterControllerHub.
  /// @param device_id ID of the heater.
  /// @param delay_ms Delay in milliseconds before the poll is queued.
  void schedule_poll(const std::string &device_id, uint32_t delay_ms);

  // === Queued writes ===

  /// @brief Run a heater entity's write request: the steps in order, then the read-backs, reporting as it goes
  /// (ADR 0141, ADR 0143).
  ///
  /// Each step goes through the function the other callers use: a register step through send_heating_command(), a
  /// reading step through write_value(); neither is sent a second way here. A climate step (a HeatingWriteRequest, what
  /// the user asked for) runs as one sequence: read_programme_state() where heating_request_reads_programme_state()
  /// says so, plan_heating_write() on heating_device_facts(), then execute_heating_plan(); a request that plans no
  /// write sends nothing and is logged here, with the reason, and reported as not sent. A step with a
  /// HeaterWriteCondition is judged right before it is sent, on what the steps before it stored: a step whose
  /// condition fails is not sent, logged, and reported as NOT_SENT, and the steps after it go on. After the last step,
  /// every register step marked HeaterWriteStep::read_back whose write the heater acknowledged is read back through
  /// read_heating_register() with the full retry budget, the step written last first; a write the heater did not
  /// acknowledge is not read back (the exchange has logged it). Every step is attempted whatever the earlier ones came
  /// to, unless its condition is HeaterWriteCondition::PREVIOUS_STEP_ACCEPTED: a refused brightness does not stop the
  /// switch that follows it, and a climate step is over, read-back included, before the next is planned. For a device
  /// the hub does not know, or while the hub is not set up, nothing is sent, one warning says so, and every step
  /// reports NOT_SENT.
  ///
  /// Every step is reported at two moments (HeaterWriteReportKind::STEP and STEP_OVER). STEP comes right after the
  /// step's write, before any read-back of it (a climate step: at the moment the heater acknowledged, carrying the
  /// plan), so an entity that shows a commanded value judges it then; STEP_OVER comes when nothing more happens for
  /// the step, after its read-back. The request ends with DONE, after the last read-back. The ticket of the reports
  /// is the caller's to fill in.
  ///
  /// On a unit whose commands wait (device_feature::COMMANDS_WAIT_FOR_TRANSPORT, ADR 0178) and with @p progress to
  /// continue from, a step that finds the data transport busy before any value of it went out (another controller's
  /// frame, a read of the hub, or the unit answering the open with TRANSFER_STATUS_BUSY) ends the run as ASK_AGAIN:
  /// nothing is reported for it, and the next run starts at it. With HeaterWriteProgress::give_up the step the run
  /// starts at is not sent, one warning says why, and nothing is asked again; the steps after it follow their usual
  /// conditions, and one that meets the busy transport too is reported as not sent without a second warning.
  /// @param request The device and the steps.
  /// @param report Called for every report; may be empty.
  /// @param progress The steps already over, updated as the run goes; null for a request that cannot run again.
  /// @return DONE once every step is over, ASK_AGAIN when the request has to run again.
  HeaterWriteRunEnd run_write(const HeaterWriteRequest &request, const HeaterWriteReportFn &report,
                              HeaterWriteProgress *progress = nullptr);

  // === Water heater (device_feature::WATER_HEATER) ===

  /// @brief Write both heating slots of a water heater in one frame (ADR 0168).
  /// @details Sends nothing, with one log line, unless all of these hold: the hub knows the device and is set up, the
  ///          device has device_feature::HOT_WATER_HEATING_PROGRAM, the heater has answered a read of register
  ///          0x000B with valid slots in this boot (IoDevice::heating_slots; a heater that answered it empty, or with
  ///          a time that is no time of day, is never written), and heating_slots_write_refusal() finds nothing in
  ///          the slots. The eight bytes then go out as one CMD_WRITE_PRIVATE (encode_heating_slots_write()) with the
  ///          full retry budget. An acknowledgement for another register counts as not acknowledged. The read-back is
  ///          the caller's: run_write() reads the register again for a step with HeaterWriteStep::read_back, and the
  ///          entity shows what that read stores.
  /// @param device_id Target device ID (hex string).
  /// @param slots The slots to write.
  /// @return ACCEPTED when the heater acknowledged the write; NOT_ACKNOWLEDGED when it went out and was not
  ///         acknowledged; NOT_SENT when nothing went out.
  HeaterWriteStepResult write_heating_slots(const std::string &device_id, const HeatingSlots &slots);

  /// @brief Write a value of a device through the write side of the row its capabilities select (ADR 0110): a water
  /// heater's target, mode, boost and away, a towel dryer's boost and drying durations.
  ///
  /// The row of `reading` that device_reading_row() selects says how the value is written and plan_value_write()
  /// judges it, in this order: the guard (a reading that has been read and fails it refuses; one not read yet lets the
  /// write try), the steps of the target, the target itself. The before-write, when the row has one for this value,
  /// goes first: a failure is logged and the target is sent anyway. A register write goes through
  /// send_heating_command() (the register's rule, ADR 0105), a main-parameter or functional-parameter EXECUTE through
  /// the bare operation without the cover's movement bookkeeping. A value the row refuses is logged, never sent, and
  /// returned as NOT_SENT. After an accepted write the row's read side is read again (read_back_()), so the entity
  /// shows what the heater then holds, and then the read side of each reading the row's write names
  /// (ValueWrite::changes, ADR 0142: a water heater's mode names its target), each the way that reading's own row says;
  /// a missed read-back does not undo the write. The next poll moves to HEATING_POST_WRITE_POLL_DELAY_MS from now.
  /// A row whose write side is a data-object entry (TransferEntryWrite, ADR 0152) is written through the data transport
  /// (write_transfer_entry_()) and read back by a queued transfer read.
  /// Gated on the capability of the selected row: a device that lacks it (a heater that is no water heater, a model
  /// with another register map, boost or away) has no way to write the value, and nothing is sent. The same holds for a
  /// zone above the ones the kind has (device_max_zone()). A setting that is read first (ValueWrite::after_read) and
  /// has no value yet is refused too, and a data object is then read at once. A register written with the limit the
  /// device reported (RegisterWrite::limit) is refused, with a log line, while the device has reported none.
  /// @param device_id Target device ID (hex string).
  /// @param reading The reading to write (DeviceReading::HOT_WATER_TARGET, HOT_WATER_MODE, HOT_WATER_BOOST,
  ///        HOT_WATER_AWAY, BOOST_DURATION, DRYING_DURATION).
  /// @param value The value in the reading's natural units (degrees, a mode number, a flag of 0 or 1, minutes).
  /// @return ACCEPTED when the device accepted the write; NOT_ACKNOWLEDGED when it went out and the device did not
  ///         acknowledge it; NOT_SENT when the row refused it (the guard, the steps, the range, an unknown limit, no
  ///         way to write it), the device is not known to the hub, or send_heating_command() did not send a register
  ///         target. The result is the target's: a before-write is not part of it. Every NOT_SENT is logged once with
  ///         its reason, here or by send_heating_command().
  /// @param accepted When not empty, called once after the device acknowledged the target and before the row's
  ///        read side is read again; never for another result, and not for a run length written ahead of it.
  HeaterWriteStepResult write_value(const std::string &device_id, ReadingRef reading, float value,
                                    const std::function<void()> &accepted = {});

  /// @brief Program an absence of an electric storage water heater between two dates (ADR 0161).
  /// @details First writes 0 to the away flag, which ends an absence that runs or is programmed: a heater whose flag
  ///          reads 1 acknowledges the dated value and keeps the absence it has. Then writes what a vendor bridge
  ///          writes for a dated absence, in its order: the start to register 0x0062 and
  ///          the end to register 0x0063 (each in the eight bytes of a heater clock, encode_clock_register_write()),
  ///          then DHW_AWAY_FLAG_DATED to the away flag (DeviceRegister::DHW_AWAY_FLAG, through
  ///          send_heating_command()). The heater keeps the dates: it leaves the absence at the end with no further
  ///          frame from anyone, so a hub that goes away later leaves it heating again on time. Each write must be
  ///          acknowledged before the next is sent; the away flag is then read back, so the entity shows it, and an
  ///          absence the heater does not hold is reported as not acknowledged (a missed read-back is not). Gated on
  ///          DeviceFeature::HOT_WATER_AWAY_FLAG (the away flag register). Without @p from the start is the hub's time
  ///          (`time_id:`), and nothing is sent while the hub has no valid time; with a time source, an end that is not
  ///          after the hub's time is refused too.
  /// @param device_id Target device ID (hex string).
  /// @param from The start, in the local time of the house; nullopt: the hub's time now.
  /// @param until The end, in the local time of the house; must be after the start.
  /// @param why Set to the reason when the result is NOT_SENT or NOT_ACKNOWLEDGED (which write), for the action's
  ///        result; may be null.
  /// @return ACCEPTED when the four writes were acknowledged and the flag did not read back 0; NOT_ACKNOWLEDGED when
  ///         one went out and was not (the ones after it are not sent), or the flag read back 0; NOT_SENT when nothing
  ///         was sent.
  HeaterWriteStepResult set_dhw_away(const std::string &device_id, const std::optional<HeaterClock> &from,
                                     const HeaterClock &until, std::string *why = nullptr);

  /// @brief The range a water heater's target is encoded over, which is the range its card offers.
  /// @param device_id Target device ID (hex string).
  /// @return The range of the heater's target row; NaN at both ends for an unknown device.
  [[nodiscard]] HeatingCardRange water_heater_target_range(const std::string &device_id) const;

  /// @brief The step a water heater's card offers its target in, when the heater takes only steps.
  /// @param device_id Target device ID (hex string).
  /// @return The step of the heater's target row (value_write_step()); nullopt for a target that takes any value or an
  ///         unknown device, and the card then offers its own fine step.
  [[nodiscard]] std::optional<float> water_heater_target_step(const std::string &device_id) const;

  /// @brief The name a water heater's mode row gives a mode: the modes the heater has are the ones it names.
  /// @param device_id Target device ID (hex string).
  /// @param mode The mode.
  /// @return The value name of the heater's row of DeviceReading::HOT_WATER_MODE; nullptr for a mode it does not name,
  ///         a row without names and an unknown device.
  [[nodiscard]] const char *water_heater_mode_name(const std::string &device_id, DhwMode mode) const;

  /// @brief Read one register of a water heater and store it in the readings that are the register.
  /// @details The read of read_heating_register() under the family gate of device_takes_register(). A value no reading
  ///          takes (an empty value, a mode byte never seen) is logged at DEBUG and leaves the readings as they were;
  ///          it is still an answer, not a failed read. The first value of the brand register is logged.
  /// @param device_id Target device ID.
  /// @param fn A DeviceRegister::DHW_* register.
  /// @param max_tries Transmit-attempt cap.
  /// @param judging JUDGED (the default), or READ_BACK for the read of a register that was just written.
  /// @return true when the device answered; a repeat of the heater's previous answer or an answer a control read could
  ///         not settle is stored nowhere and still counts as an answer.
  bool read_dhw_reading(const std::string &device_id, DeviceRegister fn, uint8_t max_tries,
                        ReadJudging judging = ReadJudging::JUDGED);

  /// @brief Read a water heater's target, capabilities and boost and away state: the status read
  /// DHW_STATUS_FPI1 / DHW_STATUS_FPI2 (create_status_mp_fp_read()), whose reply the hub's status
  /// decoder stores as readings (apply_dhw_status_reply()).
  /// @param device_id Target device ID.
  /// @param max_tries Transmit-attempt cap.
  /// @return true when the device answered.
  bool read_dhw_status(const std::string &device_id, uint8_t max_tries);

 private:
  /// @brief What a read of one heating register came to.
  enum class HeatingRead : uint8_t {
    VALUE,      ///< The heater answered with a value, which is stored.
    EMPTY,      ///< The heater answered the register without a value: it does not hold it.
    REPEATED,   ///< The answer repeats the heater's previous answer (a control read showed it): it does not hold it.
    UNSETTLED,  ///< The answer equals the previous one and a control read could not tell: nothing is stored.
    NO_ANSWER,  ///< No usable answer (no exchange, a rejected read, no record).
  };

  /// One register reply of a device: the register and the value bytes it answered with.
  struct RegisterReply {
    uint8_t reg_hi{0};
    uint8_t reg_lo{0};
    std::vector<uint8_t> value;  ///< Empty for a reply without a value, and for "no reply yet".
  };

  /// What the controller keeps per device and boot to tell a value from a repeat (judge_register_answer_()); nothing
  /// is persisted.
  struct RegisterReadState {
    RegisterReply previous;             ///< The register reply before the last one.
    RegisterReply last;                 ///< The last register reply.
    std::vector<RegisterReply> proven;  ///< Registers shown to answer with their own value, the latest bytes each; the
                                        ///< most recently proven last.
  };

  /// @brief Remember an answered register read as the device's last reply.
  /// @details The reply before it becomes the one the judge compares with; a proven register's latest bytes are kept
  ///          current, so a control read always has the bytes the heater gave last.
  /// @param device_id Target device ID.
  /// @param reg_hi High byte of the register read.
  /// @param reg_lo Low byte of the register read.
  /// @param value The value bytes of the reply (inside the reply frame); may be empty.
  void note_register_reply_(const std::string &device_id, uint8_t reg_hi, uint8_t reg_lo,
                            std::span<const uint8_t> value);

  /// @brief Record a register as shown to answer with its own value: the most recently proven is the last entry.
  /// @param device_id Target device ID.
  /// @param reg_hi High byte of the register.
  /// @param reg_lo Low byte of the register.
  /// @param value The value bytes it answered with, kept as the bytes a control read may compare with.
  void mark_register_proven_(const std::string &device_id, uint8_t reg_hi, uint8_t reg_lo,
                             std::span<const uint8_t> value);

  /// @brief Judge the value bytes a register read has just answered with: a value of the register, or a repeat of the
  ///        previous answer (decisions_registers.h, ADR 0104).
  /// @details The one rule every register value passes before it is stored or counted. A register already proven on
  ///          the device in this boot, and an answer that differs from the reply before it, are the register's own
  ///          (VALUE, and the register is proven). An answer that equals the reply before it gets a control read: a
  ///          register proven with other bytes is read, then this register is asked again, with the caller's try cap. A
  ///          second answer that followed the control is a repeat (REPEATED); one that kept its bytes is real (VALUE,
  ///          proven). A missed control or second read, no register to control with, or other bytes settle nothing
  ///          (UNSETTLED, asked again at the next poll).
  /// @param device_id Target device ID.
  /// @param reg_hi High byte of the register.
  /// @param reg_lo Low byte of the register.
  /// @param label The register's name, for the second read and the log.
  /// @param answer The value bytes of the answer, not empty; read_private_register() has just recorded them as the last
  ///        reply.
  /// @param max_tries Transmit-attempt cap of the control read and the second read.
  /// @return VALUE, REPEATED or UNSETTLED.
  HeatingRead judge_register_answer_(const std::string &device_id, uint8_t reg_hi, uint8_t reg_lo, const char *label,
                                     std::span<const uint8_t> answer, uint8_t max_tries);

  /// @brief The control read of judge_register_answer_(): read a proven register with bytes other than `answer`, ask
  ///        the register again and decide by decisions::classify_control_outcome().
  /// @details The control is the most recently proven register whose answer has another length than `answer`, else the
  ///          most recently proven one with other bytes (decisions::classify_control_fit()).
  /// @param device_id Target device ID.
  /// @param reg_hi High byte of the register under suspicion.
  /// @param reg_lo Low byte of the register under suspicion.
  /// @param label The register's name.
  /// @param answer The suspect answer's value bytes.
  /// @param max_tries Transmit-attempt cap of the two reads.
  /// @return REPEATED, VALUE (the answer is real) or UNSETTLED.
  HeatingRead settle_equal_answer_(const std::string &device_id, uint8_t reg_hi, uint8_t reg_lo, const char *label,
                                   std::span<const uint8_t> answer, uint8_t max_tries);

  /// What each device's register replies have shown so far in this boot, by device ID.
  std::map<std::string, RegisterReadState> register_reads_;

  /// What the clock step knows of a heater that asked for it, per device and boot; nothing is persisted.
  struct ClockSyncState {
    std::optional<uint32_t>
        next_check_ms;           ///< The hub's millisecond counter when the next check is due; empty: due now.
    bool set{false};             ///< The heater asked for its clock to be set (`sync_clock: true`).
    bool show{false};            ///< The heater asked for the difference to be shown (`clock_difference:`).
    bool no_clock{false};        ///< The heater answered the clock read as one without the register.
    bool write_failed{false};    ///< A write did not hold: no further clock frame in this boot.
    bool does_not_stay{false};   ///< Set decisions::HEATER_CLOCK_MAX_SETS_IN_A_ROW times in a row and off again: no
                                 ///< further clock frame in this boot (ADR 0144).
    uint8_t sets_in_a_row{0};    ///< Checks directly before now that each ended in a write that held.
    bool written{false};         ///< A water heater's blind write was acknowledged once in this boot (ADR 0162).
    uint8_t misses_in_a_row{0};  ///< Blind writes directly before now that the heater did not take (ADR 0162).
  };

  /// The heaters that asked for their clock. A heater without an entry is never sent a clock frame.
  std::map<std::string, ClockSyncState> clock_sync_;

  /// What the heating slots step knows of a heater that asked for them, per device and boot; nothing is persisted.
  struct HeatingSlotsState {
    bool no_register{false};     ///< The heater answered the read without the register's eight bytes: not asked again.
    bool invalid_logged{false};  ///< The heater's answer was no slots (a time that is no time of day) and was said so.
  };

  /// The heaters that asked for their heating slots. A heater without an entry is never read or written there.
  std::map<std::string, HeatingSlotsState> heating_slots_;

  /// What a read of the heating slots register came to.
  enum class HeatingSlotsRead : uint8_t {
    STORED,     ///< The heater answered valid slots, now on its record.
    INVALID,    ///< Eight bytes with a time that is no time of day: the whole value is invalid and nothing is stored.
    NO_SLOTS,   ///< The heater does not hold the register: no value bytes, another length, or a copy of a reply before.
    NO_ANSWER,  ///< No usable answer, or one that cannot be told from a copy: nothing is decided.
  };

  /// @brief Read register 0x000B and keep what it holds on the device record, notifying the entities when it changed.
  /// @param device_id Target device ID.
  /// @param max_tries Transmit-attempt cap.
  /// @param judging JUDGED for the poll (the answer must pass the rule of ADR 0104), READ_BACK for the read of slots
  ///        that were just written.
  /// @return What the read came to. INVALID clears the stored slots, so the heater is not written until it answers
  ///         valid ones.
  HeatingSlotsRead read_heating_slots_(const std::string &device_id, uint8_t max_tries, ReadJudging judging);

  /// @brief The dates of an electric water heater's dated absence, read as a step of its poll (ADR 0161).
  /// @details While the away flag says an absence is held, reads registers 0x0062 and 0x0063 and keeps them on the
  ///          device record (IoDevice::dhw_absence) for the entities that show them, with the minutes the record
  ///          already has (decisions::absence_date_from_answer()). With a flag of 0, and during an absence the hub
  ///          started with no end, it sends nothing and clears them. A flag of 1 does not say whether the absence has
  ///          an end, so the dates are then judged by the hub's time
  ///          (decisions::absence_dates_are_of_an_earlier_one()). A read that misses keeps the dates the record has:
  ///          the poll ends as it would without the step.
  /// @param device_id Target device ID (hex string).
  /// @param max_tries Attempts per read.
  void read_dhw_absence_(const std::string &device_id, uint8_t max_tries);

  /// @brief An electric water heater's reported model name, read once after the hub starts.
  /// @details Reads register 0x0040 (DHW_MODEL_NAME_REGISTER) through read_model_name_register_() and keeps the name
  ///          on the device record (IoDevice::reported_model_name) for the text sensor, once one asked
  ///          (enable_model_name()). It shares the run bookkeeping of check_heater_model(): a read that is not
  ///          answered is tried again at the next poll, at most decisions::HEATER_MODEL_CHECK_MAX_RUNS times; an
  ///          answer without a value is an empty name. Never fails the poll.
  /// @param device_id Target device ID (hex string).
  /// @param max_tries Attempts per read.
  void read_model_name_(const std::string &device_id, uint8_t max_tries);

  /// @brief Read one ASCII name register: the step that check_heater_model() and read_model_name_() share.
  /// @param device_id Target device ID (hex string).
  /// @param reg_hi High byte of the register (its family).
  /// @param reg_lo Low byte of the register.
  /// @param label Name of the register in the logs.
  /// @param max_tries Attempts per read.
  /// @return The name as decisions::format_heater_model_name() prints it (empty when the answer carried no value), or
  ///         nothing when the read was not answered.
  std::optional<std::string> read_model_name_register_(const std::string &device_id, uint8_t reg_hi, uint8_t reg_lo,
                                                       const char *label, uint8_t max_tries);

  /// @brief Send the writes of set_dhw_away(), in their order, up to the first that is not acknowledged.
  /// @param device_id Target device ID (hex string).
  /// @param start The start, already checked.
  /// @param until The end, already checked.
  /// @param failure Set to the reason when the result is not ACCEPTED: which write failed.
  /// @return ACCEPTED when every write was acknowledged; the result of the write that was not otherwise.
  HeaterWriteStepResult write_absence_(const std::string &device_id, const HeaterClock &start, const HeaterClock &until,
                                       std::string &failure);

  /// @brief Write one date of a dated absence to its register.
  /// @param device_id Target device ID (hex string).
  /// @param register_low Low byte of the register: DHW_ABSENCE_START_REGISTER or DHW_ABSENCE_END_REGISTER.
  /// @param clock The date.
  /// @param label What the log calls the write.
  /// @return ACCEPTED when the heater acknowledged it, NOT_ACKNOWLEDGED when it did not, NOT_SENT when no frame could
  ///         be built.
  HeaterWriteStepResult write_absence_date_(const std::string &device_id, uint8_t register_low,
                                            const HeaterClock &clock, const char *label);

  /// @brief Drop what the record knows of a water heater's absence after an acknowledged write of its away flag.
  /// @details Keeps it when 1 goes to a heater whose flag already reads 1 and whose dates are known: the dated absence
  ///          that runs is taken to go on.
  /// @param device_id Target device ID (hex string).
  /// @param flag The value written.
  void note_away_flag_written_(const std::string &device_id, float flag);

  /// What a read of a register that holds a fixed number of value bytes came to.
  enum class RegisterBytesRead : uint8_t {
    BYTES,      ///< The register's bytes, which the heater gave as its own.
    NOT_HELD,   ///< The heater does not hold the register: no value bytes, another length, or a copy of the reply
                ///< before.
    NO_ANSWER,  ///< No usable answer, or one that cannot be told from a copy: nothing is decided.
  };

  /// @brief Read a register whose value has a fixed size, for the registers that are not a row of the table (the
  /// clock, the heating slots).
  /// @param device_id Target device ID.
  /// @param reg_hi The register's family (high byte).
  /// @param reg_lo The register (low byte).
  /// @param label The register's name in logs.
  /// @param value_size The number of value bytes the register holds.
  /// @param max_tries Transmit-attempt cap.
  /// @param judging JUDGED: the answer must pass the rule of ADR 0104 (eight bytes may still be the previous
  ///        register's reply repeated; the control read settles it). READ_BACK: the reply follows a write.
  /// @param[out] bytes The value bytes when BYTES is returned.
  /// @return What the read came to.
  RegisterBytesRead read_register_bytes_(const std::string &device_id, uint8_t reg_hi, uint8_t reg_lo,
                                         const char *label, size_t value_size, uint8_t max_tries, ReadJudging judging,
                                         std::vector<uint8_t> &bytes);

  /// What a read of the clock register came to.
  enum class ClockRead : uint8_t {
    DECODED,    ///< Eight value bytes, which the heater gave as its own.
    NO_CLOCK,   ///< The heater does not hold the register: no value bytes, another length, or a copy of the reply
                ///< before.
    NO_ANSWER,  ///< No usable answer, or one that cannot be told from a copy: nothing is decided.
  };

  /// @brief The hub's local time from HeaterControllerHub::wall_clock, if it is a date and time the clock rules can
  /// use (heater_clock_is_valid()).
  /// @details A time outside that range (a year past HEATER_CLOCK_YEAR_MAX, a leap second) counts as no time: the
  ///          distance of two clocks is defined only for valid clocks, so such a time would make every heater look in
  ///          step, and the encoder would refuse to write it.
  /// @return The time, or nothing while there is no time source or no usable time.
  [[nodiscard]] std::optional<HeaterClock> hub_time_() const;

  /// @brief Keep the distance of a heater's clock to the hub's time on its record, and tell the entities when it
  /// changed.
  /// @param device_id Target device ID.
  /// @param difference_s The heater's clock minus the hub's time in seconds; nullopt for no value.
  void note_clock_difference_(const std::string &device_id, std::optional<int64_t> difference_s);

  /// @brief Read the clock register of a kind of heater and decode it.
  /// @param device_id Target device ID.
  /// @param kind The clock register of the heater's kind.
  /// @param max_tries Transmit-attempt cap.
  /// @param judging JUDGED for the check (the answer must pass the rule of ADR 0104), READ_BACK for the read of a clock
  ///        that was just written.
  /// @param[out] clock The decoded clock when DECODED is returned.
  /// @return What the read came to.
  ClockRead read_heater_clock_(const std::string &device_id, const ReadableClockKind &kind, uint8_t max_tries,
                               ReadJudging judging, DecodedHeaterClock &clock);

  /// @brief Write the hub's local time to an electric storage water heater's clock register 0x000F, which cannot be
  /// read: the water heater's form of the clock step (ADR 0162).
  /// @details Sends nothing while the hub has no valid time. An acknowledged write sets the next write an hour later
  ///          and is logged at INFO the first time in the boot, at DEBUG after; a write the heater does not
  ///          acknowledge, or acknowledges for another register or with another time
  ///          (more than decisions::HEATER_CLOCK_CONFIRM_TOLERANCE_S off), is logged at WARN once per run of misses and
  ///          stays due, so the next poll sends it again; after decisions::HEATER_CLOCK_MAX_QUICK_RETRIES misses in a
  ///          row the next try waits an hour. An acknowledgement without a value counts as taken: the register reads
  ///          back empty too.
  /// @param device_id Target device ID.
  /// @param state The heater's clock state.
  void write_dhw_clock_(const std::string &device_id, ClockSyncState &state);

  /// @brief Write the hub's time to a heater whose clock is off, read it back and log the outcome.
  /// @details The time is the nearest whole minute where ReadableClockKind::set_to_whole_minute says so; the read-back
  ///          may then be off by that rounding on top of decisions::HEATER_CLOCK_CONFIRM_TOLERANCE_S.
  /// @param device_id Target device ID.
  /// @param kind The clock register of the heater's kind.
  /// @param state The heater's clock state; receives the next check and one more set in a row, or the stop after a
  ///        write that did not hold.
  /// @param before The heater's clock as it was read.
  void set_heater_clock_(const std::string &device_id, const ReadableClockKind &kind, ClockSyncState &state,
                         const DecodedHeaterClock &before);

  /// @brief Read back the register a write changed.
  ///
  /// Like read_heating_register() with the read-back's tries. A read-back of the override register of a heater
  /// whose programme runs also moves the stored temperature in force to the value it reads, so what the card
  /// shows is the new target before the poll that reads that register.
  /// @param device_id Target device ID (hex string).
  /// @param fn Register to read back.
  /// @param[out] value_out Decoded value; untouched when the read-back failed.
  /// @return What the read-back came to (read_and_store_heating_register_()).
  HeatingRead read_back_heating_register_(const std::string &device_id, DeviceRegister fn, float *value_out);

  /// @brief The read and store behind read_heating_register(), read_back_heating_register_() and the poll of
  ///        the temperature in force.
  /// @details Every value the heater answers with passes judge_register_answer_() before it is stored: some towel
  ///          dryers answer a register they do not hold with the value bytes of the register read before it (register
  ///          0x0110 answered the eight clock bytes of 0x010F in the corpus captures
  ///          atlantic_adelis_probe_register_01_sweep and atlantic_adelis_probe_register_01_sweep_drying; issue #263
  ///          shows the same on a Thermor Symphonik), and a copy that fits the register's codec would otherwise be
  ///          shown as its reading. An empty answer is the other way a heater says it does not hold a register (EMPTY).
  /// @param device_id Target device ID (hex string).
  /// @param fn Register to read.
  /// @param[out] value_out Decoded value; nullptr when only the stored reading is wanted.
  /// @param max_tries Transmit-attempt cap.
  /// @param follow_override True to carry the temperature in force along with a read of the override register.
  /// @param judging JUDGED: a value passes judge_register_answer_() before it is stored; nothing is stored from a
  ///        repeat or an unsettled answer. READ_BACK: the reply follows a write and is stored as it is.
  /// @return VALUE when the device answered and the reply decoded to a value for `fn`; EMPTY when it answered
  ///         without one; REPEATED or UNSETTLED when the answer equals the reply before it and the control read says it
  ///         is a repeat or cannot tell.
  HeatingRead read_and_store_heating_register_(const std::string &device_id, DeviceRegister fn, float *value_out,
                                               uint8_t max_tries, bool follow_override,
                                               ReadJudging judging = ReadJudging::JUDGED);

  /// @brief The exchange every heating frame shares: run it through HeaterControllerHub::exchange (the
  /// shared bookkeeping, no poll backoff since the heater poll keeps its own), stamp link health of a
  /// reply, notify the entities and report whether the device answered with CMD_WRITE_PRIVATE_ACK
  /// (ADR 0082). An acknowledged reply is notified only with AckNotify::NOW: with AckNotify::BY_CALLER the caller
  /// notifies once it has stored what the reply holds.
  /// @param device_id Target device ID.
  /// @param label What was sent, for the log ("comfort_setpoint", "read room_temperature").
  /// @param request The framed CMD_WRITE_PRIVATE request.
  /// @param[out] response The device's reply; valid when ACKNOWLEDGED is returned.
  /// @param max_tries Transmit-attempt cap.
  /// @param notify Who notifies the entities of an acknowledged reply (see read_private_register()).
  /// @param miss_log The level at which a missing acknowledgement is logged. The exchange's debug snapshot is logged
  ///        here only for a reply that is not CMD_WRITE_PRIVATE_ACK; the hub's exchange logs it for every other miss.
  /// @return ACKNOWLEDGED only if the reply is a CMD_WRITE_PRIVATE_ACK; NOT_ACKNOWLEDGED for every other end.
  HeatingExchangeEnd exchange_heating_(const std::string &device_id, const char *label, const IoFrame &request,
                                       IoFrame &response, uint8_t max_tries, AckNotify notify = AckNotify::NOW,
                                       MissLog miss_log = MissLog::WARN);

  /// @brief After a climate step that wrote a preset starting a timed run: write the length the user set for the run
  /// to the run's time-left register (ADR 0153).
  /// @details Writes only when the preset names a run-length reading (HeatingPresetEntry::run_length), the heater
  ///          acknowledged the preset, its read-back shows that run on (timed_run_is_on()) and a length is held
  ///          (IoDevice::run_lengths); the write is write_value(), so the reading's write row and the maximum the
  ///          heater reported bound it. A write that fails is logged and the run lasts the heater's maximum. A run the
  ///          panel started is never written.
  /// @param device_id Target device ID.
  /// @param plan The plan the climate step executed and the heater accepted.
  void write_run_length_after_start_(const std::string &device_id, const HeatingWritePlan &plan);

  /// @brief Refuse the write of a setting the hub has no valid value of (ValueWrite::after_read, ADR 0168).
  /// @details Logs one warning and has a data object read at once, so that a later try can succeed.
  /// @param device_id Target device ID.
  /// @param row The setting's row.
  /// @param zone The zone of the setting.
  /// @return HeaterWriteStepResult::NOT_SENT.
  HeaterWriteStepResult refuse_unread_setting_(const std::string &device_id, const DeviceReadingRow &row, uint8_t zone);

  /// @brief Before a row's write of a value other than 0 starts a run (ValueWrite::run_length), write the length the
  /// user set for it.
  /// @details write_value() of the run-length reading, so its row bounds the length. Nothing is written for a row
  ///          that starts no run, for a value of 0 or while no length is held, and the run then lasts the length the
  ///          device keeps.
  /// @param device_id Target device ID.
  /// @param row The row being written.
  /// @param value The value being written.
  /// @param zone The zone written; a length that belongs to a zone is that zone's.
  /// @return ACCEPTED when the row's write may go on: the length was written, or there was none to write; otherwise
  ///         the length write's result.
  HeaterWriteStepResult write_run_length_before_start_(const std::string &device_id, const DeviceReadingRow &row,
                                                       float value, uint8_t zone);

  /// @brief Run one climate step of a queued request: the read of what the heater runs, the plan, the write and its
  /// read-back, reporting both moments of the step.
  /// @details Reports STEP when the heater acknowledged the write (from inside execute_heating_plan()'s hook, before
  ///          the read-back) or, for a write it did not take or a request that planned no write, right away; then
  ///          STEP_OVER. The report carries the plan.
  /// @param device_id Target device ID.
  /// @param step The step, as the request had it, for the reports.
  /// @param request What the user asked for.
  /// @param report Receives the reports; may be empty.
  /// @return How the step ended: NOT_SENT for a request that plans no write.
  HeaterWriteStepResult run_climate_step_(const std::string &device_id, const HeaterWriteStep &step,
                                          const HeatingWriteRequest &request, const HeaterWriteReportFn &report);

  /// @brief Judge a step's condition right before it is sent, and log a step that is not.
  /// @param request The request the step belongs to.
  /// @param index The step's place in the request.
  /// @param results What the steps before it came to, one per step of the request.
  /// @return false when the condition fails: the step before was not acknowledged (PREVIOUS_STEP_ACCEPTED), or the
  ///         water heater takes no target now (step_refusal_()).
  [[nodiscard]] bool step_may_be_sent_(const HeaterWriteRequest &request, size_t index,
                                       std::span<const HeaterWriteStepResult> results) const;

  /// @brief Judge a step's condition on the readings stored now, and log a target that is not sent.
  /// @param request The request the step belongs to (its away step is the request's away).
  /// @param step The step about to be sent.
  /// @return NONE when the step is sent (also for a step whose condition is not WATER_HEATER_TAKES_TARGET), else why
  ///         it is not.
  [[nodiscard]] WaterHeaterTargetRefusal step_refusal_(const HeaterWriteRequest &request,
                                                       const HeaterWriteStep &step) const;

  /// @brief Write one step of a queued request through the function its target names.
  /// @param device_id Target device ID.
  /// @param step A register (send_heating_command()) or a reading (write_value()).
  /// @param accepted As write_value()'s; a register or a heating slots step reads nothing back itself and never calls
  ///        it.
  /// @return How the step ended: what send_heating_command() or write_value() reports for its target.
  HeaterWriteStepResult write_step_(const std::string &device_id, const HeaterWriteStep &step,
                                    const std::function<void()> &accepted);

  /// @brief Write one register of a water heater, then read it back.
  ///
  /// Shared by the mode setter and the boost and away duration writes: the shared register write
  /// (send_heating_command(): the family gate, the value judged by the register's row, the exchange with the full
  /// retry budget, the ack log), then the read-back (read_dhw_reading()), which updates the readings; the next poll
  /// moves to HEATING_POST_WRITE_POLL_DELAY_MS from now.
  /// @param device_id Target device ID.
  /// @param fn The register written, which is also the one read back.
  /// @param value The value, as the register's row takes it.
  /// @return What send_heating_command() reported; a missed read-back does not change an ACCEPTED.
  HeaterWriteStepResult write_dhw_register_(const std::string &device_id, DeviceRegister fn, float value);

  /// @brief Send the write a reading's write has before its target, and say so when it did not go through.
  /// @details The target is sent either way (ADR 0081): the heater has been seen to ignore the before-write, and the
  ///          target is what changes the state. The line names whether the frame went out, so it is true for a write
  ///          the controller refused as well as for one the heater did not acknowledge.
  /// @param device_id Target device ID.
  /// @param before The register write to send first.
  /// @param target_name The reading the write is for, named in the line.
  void write_before_target_(const std::string &device_id, const FixedRegisterWrite &before, const char *target_name);

  /// @brief Read the readings a row's write names (ValueWrite::changes), each the way its own row says (read_back_()).
  /// @param device_id Target device ID.
  /// @param row The row that was written. A reading the device's capabilities give no row is skipped.
  /// @param zone The zone that was written; a named reading that belongs to a zone is read in it.
  void read_back_changes_(const std::string &device_id, const DeviceReadingRow &row, uint8_t zone);

  /// @brief Read a row's read side again after a write of its value.
  /// @param device_id Target device ID.
  /// @param row The row that was written: a register source is read from its register, a status source by the status
  ///        read, a data object by a queued transfer read (the entity shows it when the read ends). Any other source
  ///        kind reads nothing.
  /// @param zone The zone whose entry is read.
  /// @param twice The next read of a data object is discarded and read again (TransferWriteEntry::read_back_twice).
  void read_back_(const std::string &device_id, const DeviceReadingRow &row, uint8_t zone, bool twice = false);

  /// @brief Write one entry of the device's data object through the data transport (ADR 0152).
  /// @details Runs a TransferWriteSession through the hub's recorded exchange: the write open, the data block and the
  ///          close, TRANSFER_STEP_GAP_MS apart, blocking like a register write's sequence. Nothing is sent while
  ///          another controller uses the device's data transport or a read of it is open (one log line, or none when
  ///          the request is to run again, ADR 0178). After an accepted write the row's read side is queued again, then
  ///          the readings the write names. A write the device answers with an error reply is logged with the result's
  ///          name, for BAD_MAC with what to do about it.
  /// \todo Confirmed on one Atlantic Naia (issue #281, corpus `atlantic_naia_exchange_write_heating_mode_sx1276`);
  ///       confirm on a second model.
  /// @param device_id Target device ID.
  /// @param row The row that was written; its write side names the entry.
  /// @param plan The plan plan_value_write() made: the entry and the value.
  /// @param zone The zone the entry belongs to, for the read-backs and the log.
  /// @param accepted As write_value()'s.
  /// @return ACCEPTED when the device acknowledged the data block; NOT_ACKNOWLEDGED when the device did not take the
  ///         write (declined the open, silent, or did not acknowledge the block); NOT_SENT when nothing went out, which
  ///         includes a unit whose commands wait answering the open with TRANSFER_STATUS_BUSY.
  HeaterWriteStepResult write_transfer_entry_(const std::string &device_id, const DeviceReadingRow &row,
                                              const ValueWritePlan &plan, uint8_t zone,
                                              const std::function<void()> &accepted);

  /// @brief What the step run_write() is sending may do about a busy data transport, and what it saw of it.
  /// Zeroed between steps and for every other caller of write_value(), which therefore never asks again.
  struct StepTransport {
    bool may_ask_again{false};  ///< The unit's commands wait and the request can run again.
    bool value_sent{false};     ///< A data block of the step went out, so the step is never sent again.
    bool ask_again{false};      ///< The step ran into a busy transport and is to be run again.
    /// An earlier step of the request was given up on the busy transport, with the one warning of the request.
    bool busy_is_logged{false};
  };
  StepTransport step_transport_;

  /// @brief Note that the step being sent found the data transport busy.
  /// @return True when the request is to run again from this step: the caller reports and logs nothing.
  bool ask_again_();

  /// @brief The read-backs run_write() does after its last step, the step written last first, each ending its step.
  /// @param request The request that ran.
  /// @param results The result of every step of it.
  /// @param report Gets the STEP_OVER of each step read back; may be empty.
  void read_back_steps_(const HeaterWriteRequest &request, std::span<const HeaterWriteStepResult> results,
                        const HeaterWriteReportFn &report);

  /// @brief Send the EXECUTE that sets functional parameter 16 (DHW_FP_OPERATING_MODE), keeping the main parameter,
  /// through the bare operation.
  /// @details It is the only functional parameter with a frame builder; write_value() refuses a row that names another
  ///          before anything is sent.
  /// @param device_id Target device ID.
  /// @param action Operation name for the logs.
  /// @param word The word the parameter takes.
  /// @return How the EXECUTE ended (execute_dhw_()).
  HeaterWriteStepResult execute_functional_parameter_(const std::string &device_id, const char *action, uint16_t word);

  /// @brief The device `device_id` names, or nullptr when it is unknown or the hub is not set up yet. The first gate of
  /// write_value(); the capability of the reading's row is the second.
  /// @param device_id Target device ID.
  /// @return The device record, or nullptr.
  [[nodiscard]] const IoDevice *device_for_write_(const std::string &device_id) const;

  /// @brief Send one water heater EXECUTE (target or operating mode) through the bare execute operation,
  /// which gates on device_feature::WATER_HEATER and arms the settle poll; on acceptance the next poll
  /// moves to HEATING_POST_WRITE_POLL_DELAY_MS from now so the heating state follows.
  /// @param device_id Target device ID.
  /// @param action Operation name for the logs.
  /// @param build Builds the EXECUTE for the device.
  /// @return ACCEPTED when the device accepted the EXECUTE; NOT_ACKNOWLEDGED when it went out and was not accepted;
  ///         NOT_SENT when the hub sent nothing (logged there).
  HeaterWriteStepResult execute_dhw_(const std::string &device_id, const char *action,
                                     const HeaterExecuteBuildFn &build);

  /// @brief What runs inside run_poll_(): the reads of one poll; receives the try cap of each read and
  /// returns true when all were answered.
  using PollBody = std::function<bool(uint8_t max_tries)>;

  /// Who runs the failure ladder after a poll (run_poll_()).
  enum class PollLadder : uint8_t {
    RUN_BY_POLL,  ///< The wrapper: clear the ladder on success, back off on failure (register and water heater).
    RUN_BY_BODY,  ///< The body's own status read already runs it (a heater read with the ordinary status read).
  };

  /// @brief Run one poll: everything around the body that the three heater polls share.
  ///
  /// Returns false without a timer when the device is not registered. Otherwise, when the hub is
  /// initialised, it opens the tracking window unless one is running, computes the try band
  /// (decisions::scheduled_poll_max_tries()), calls `body` and applies the ladder as `ladder` says. It
  /// always ends by arming the next regular poll (heater_poll_interval_ms()), also when the hub is not
  /// initialised yet or the body found nothing, so no way out of a poll stops the cadence.
  /// @param device_id Target device ID.
  /// @param ladder Who clears or backs off the failure ladder.
  /// @param body The reads of one poll.
  /// @return The body's result; false when the poll could not run.
  bool run_poll_(const std::string &device_id, PollLadder ladder, const PollBody &body);

  /// @brief Poll a register heater: the registers its reading rows select, in this order: every poll
  /// (ReadingPoll::EVERY_POLL, stopping at the first failure), the programme's temperature in force, the readings
  /// that may miss, the ones an entity asked for, the ones read until they hold a value, the heating level (the
  /// status read, on a heater whose programme period reports one) and, on a heater kind with model rows, the
  /// one-off model check once the device has answered a read. Each phase takes its registers from
  /// device_poll_reads() when it starts.
  /// @param device_id Target device ID.
  /// @return true when every register read on every poll answered.
  bool poll_registers_(const std::string &device_id);

  /// @brief The reads of one register-heater poll, in the order poll_registers_() describes.
  /// @param device_id Target device ID.
  /// @param profile The device's register profile.
  /// @param max_tries Transmit-attempt cap of each read (the poll's try band).
  /// @return true when every poll register answered.
  bool read_poll_registers_(const std::string &device_id, const HeatingProfile &profile, uint8_t max_tries);

  /// @brief Read the registers of the readings that the YAML of a heater or a water heater asked for, in the order of
  /// the reading table.
  /// @details An answer without a value (a heater without the register, or a byte the register does not use)
  ///          marks that reading absent, so its entity has no state, stops the read of that register until the next
  ///          boot (or until another read answers it with a value, mark_register_reading_absent()) and logs once
  ///          naming it. A missed read changes nothing. Each register is judged on its own.
  /// @param device_id Target device ID.
  /// @param max_tries Transmit-attempt cap of each read (the poll's try band).
  void poll_asked_registers_(const std::string &device_id, uint8_t max_tries);

  /// What an answer without a value to a read of the temperature in force may decide.
  enum class InForceEmptyAnswer : uint8_t {
    /// The heater has no such register (InForceSupport::ABSENT): for a read made right after the mode
    /// and the timed run were read, so the programme is known to run.
    MARKS_ABSENT,
    /// Nothing: for a read that goes partly by older readings, where the heater may run something else and
    /// answer without a value for that reason.
    CHANGES_NOTHING,
  };

  /// @brief Read the temperature in force of a heater's programme, when the programme runs.
  /// @details Sends nothing unless programme_period_active() holds for the stored readings, and nothing once
  ///          the heater has answered the read without a value (InForceSupport::ABSENT): that heater
  ///          has no such register, and its targets keep writing the comfort setpoint. A value marks the heater
  ///          InForceSupport::REPORTED, which then stays for this boot: neither a read with no reply
  ///          nor an answer without a value changes it. An answer without a value while the heater has not
  ///          answered one yet marks it ABSENT only as @p empty_answer allows.
  /// @param device_id Target device ID.
  /// @param profile The device's profile; its programme_period must not be nullptr.
  /// @param max_tries Transmit-attempt cap of the read (the poll's, or EXCHANGE_RETRY_COUNT before a target).
  /// @param empty_answer Whether an answer without a value may mark the heater ABSENT.
  void poll_temperature_in_force_(const std::string &device_id, const HeatingProfile &profile, uint8_t max_tries,
                                  InForceEmptyAnswer empty_answer);

  /// @brief After an acknowledged write whose read-back shows the programme running, read the temperature in
  ///        force once so the card's target is that temperature at once.
  /// @details Display only. No write decision depends on this read having happened: a target still reads the
  ///          mode, and the temperature in force only while the heater has not answered it yet
  ///          (read_programme_state()). It follows a write of the mode or of a timed run (a boost or drying
  ///          run ending), not a temporary override (its read-back already stores the value in force). It
  ///          goes through poll_temperature_in_force_(), the only writer of the stored value, which sends
  ///          nothing when the programme does not run, when the profile has no programme period or when the
  ///          heater has answered without a value, and treats a silent answer as the poll does. An answer
  ///          without a value changes nothing (InForceEmptyAnswer::CHANGES_NOTHING): on a towel dryer the
  ///          register the write did not touch (mode or timed run) is the stored one, so the heater may run
  ///          something else; the target's own read decides.
  /// @param device_id Target device ID.
  /// @param plan The plan that was just written and read back.
  void show_temperature_in_force_after_write_(const std::string &device_id, const HeatingWritePlan &plan);

  /// @brief The status read that gives a heater's period, made for a target (see read_programme_state()).
  /// @details Reads what the profile's PeriodSource says, and only while the programme runs on a heater that takes
  ///          the override in an eco period only.
  /// @param device_id Target device ID.
  /// @param profile The device's profile; has a programme period.
  /// @param[out] registers PeriodSource::REGISTERS: the registers read for this request; nullptr reads none.
  void read_period_for_target_(const std::string &device_id, const HeatingProfile &profile,
                               ProgrammeRegisterReads *registers);

  /// @brief Read the override, the temperature in force and the comfort setpoint of a radiator for its period
  ///        (period_from_registers()).
  /// @param device_id Target device ID.
  /// @param profile The device's profile; its programme period names the two registers.
  /// @param[out] registers Each register's value; a field stays empty when its read gave no value, and so do the
  ///        fields after it, whose reads are not made.
  void read_period_registers_(const std::string &device_id, const HeatingProfile &profile,
                              ProgrammeRegisterReads &registers);

  /// @brief Read the heating level a heater applies now: the status read of the main parameter, whose reply
  ///        the hub's status decoder keeps as DeviceReading::HEATING_LEVEL (apply_register_heater_status_reply()).
  /// @details An authenticated exchange of its own. A miss is not a poll failure; the next poll asks again.
  /// @param device_id Target device ID.
  /// @param max_tries Transmit-attempt cap of the read (the poll's).
  void read_heating_level_(const std::string &device_id, uint8_t max_tries);

  /// @brief Poll a heater without private registers with the ordinary status read: a heating-level heater
  /// (its level in the position field) and a temperature heater (its setpoint in the main parameter).
  /// @param device_id Target device ID.
  /// @return true when the status read was answered.
  bool poll_status_read_(const std::string &device_id);

  /// @brief Poll a water heater: the status read, then its registers (stopping at the first failure), then the
  /// registers the YAML's optional entities ask for (poll_asked_registers_(), a miss is no failure), then its brand
  /// until it has been read once (logged at INFO).
  /// @param device_id Target device ID.
  /// @return true when the status read and every register read on every poll were answered.
  bool poll_dhw_(const std::string &device_id);

  const uint8_t *node_id_;     ///< Controller node ID, owned by the hub.
  const bool *initialized_;    ///< The hub's initialized flag.
  RadioDriver *const *radio_;  ///< The hub's radio pointer, for link-health stamps.
  DeviceRegistry &registry_;   ///< Device records and entity notification.
  StatusPollPolicy &policy_;   ///< The poll ladder and tracking window.
  ExchangeEngine &engine_;     ///< Debug snapshot of the last exchange, logged on a reply that is not an ack.
  HeaterControllerHub hub_;    ///< The injected hub calls.
};

// === Decoding a heater's status answer ===

/// @brief Record what a heater commanded with an EXECUTE reports in a reply to a status poll.
///
/// A heating-level heater reports a level in the current field. A temperature heater (ADR 0169) reports its target
/// in the target field, an alias (kept as DeviceReading::HEATING_LEVEL) or a plain temperature
/// (DeviceReading::STATUS_SETPOINT, decoded over the device's encoding range, which also clears a stale alias), and
/// its room temperature in the current field (DeviceReading::STATUS_ROOM_TEMPERATURE, the same scale, cleared by a
/// value that is no temperature). A target field with neither leaves the target as it was, and neither field stands
/// in for the other. A device without a heating profile, a register heater and a level heater whose status carries no
/// level (HeatingProfile::status_reports_level false: a pilot-wire interface) are left alone. The bytes are decoded by
/// decode_status_reading().
/// \todo Untested: the target and current fields of a thermostat and a heat pump have not been seen on hardware.
/// @param id Device ID for the log line.
/// @param dev Device record to update.
/// @param target_field The two bytes of the target main parameter of a reply to a status poll.
/// @param current_field The two bytes of the current main parameter of the same reply.
void apply_heating_main_parameter(const std::string &id, IoDevice &dev, std::span<const uint8_t> target_field,
                                  std::span<const uint8_t> current_field);

/// @brief Apply the reply to a register heater's main-parameter status read: its main parameter is the
/// heating level the heater applies now (a towel dryer in its programme answers comfort or eco).
///
/// Only the level (DeviceReading::HEATING_LEVEL) is taken: a register heater's mode, temperatures and presets come from
/// its registers. A main parameter that is not a level clears the stored level. The ack of an EXECUTE is not decoded (a
/// register heater is never sent one).
/// @param id Device ID for the log line.
/// @param dev Device record to update.
/// @param frame A CMD_PRIVATE_RESP from the heater whose data holds the main parameter (checked by the caller).
/// @param trust_position True for a reply to a status read, false for the ack of an EXECUTE.
void apply_register_heater_status_reply(const std::string &id, IoDevice &dev, const IoFrame &frame,
                                        bool trust_position);

/// @brief Apply a water heater's status reply: its main parameter is the target temperature; the operating-mode
/// read (FP15, FP16) adds its capabilities and the boost and away state. A heater whose away row reads the main
/// parameter (an Atlantic Explorer V4) takes its away state from there instead.
///
/// A water heater has no position, no movement and no battery: the cover parts of the status path (the
/// stopped flag, target/current position, the follow-up window, the moving evidence, the last-command
/// record) must not touch it, so it never reaches them. Only a reply to a status read carries the target;
/// the ack of an EXECUTE echoes the request and is not decoded.
/// @param id Device ID for the log line.
/// @param dev Device record to update.
/// @param frame A CMD_PRIVATE_RESP from the heater.
/// @param trust_position True for a reply to a status read, false for the ack of an EXECUTE.
void apply_dhw_status_reply(const std::string &id, IoDevice &dev, const IoFrame &frame, bool trust_position);

}  // namespace home_io_control
}  // namespace esphome
