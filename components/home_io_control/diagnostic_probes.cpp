/// @file diagnostic_probes.cpp
/// @brief Diagnostic probes: the probe table and frame builders, probe_device(), probe_sweep() and the
///        data-transport read.
/// @ingroup hioc_hub

#include "diagnostic_probes.h"

#include "entity_helpers.h"
#include "log_helpers.h"
#include "proto_codecs.h"
#include "proto_commands.h"
#include "proto_device_types.h"
#include "proto_heating_profiles.h"
#include "proto_private_registers.h"
#include "proto_timing.h"
#include "proto_transfer_tables.h"
#include "transfer_session.h"

#include "esphome/core/application.h"
#include "esphome/core/hal.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

namespace esphome {
namespace home_io_control {

namespace {

// --- Diagnostic probe names (probe_device()/probe_sweep() `probe` argument) ---
constexpr const char *PROBE_NAME_PRIVATE_FN = "private_fn";          ///< Q0: create_private_function().
constexpr const char *PROBE_NAME_PRIVATE_FN_SUB = "private_fn_sub";  ///< CMD_PRIVATE fn 0x09, chosen second byte.
constexpr const char *PROBE_NAME_STATUS_EXT = "status_ext";          ///< Q1: create_get_status_extended().
constexpr const char *PROBE_NAME_STATUS_EXT_FN6 = "status_ext_fn6";  ///< Extended CMD_PRIVATE at function ID 0x06.
constexpr const char *PROBE_NAME_STATUS_EXT_FN9 = "status_ext_fn9";  ///< Extended CMD_PRIVATE at function ID 0x09.
constexpr const char *PROBE_NAME_GET_INFO1 = "get_info1";            ///< create_get_info1() (0x54, no payload).
constexpr const char *PROBE_NAME_GET_INFO2 = "get_info2";            ///< create_get_info2() (0x56, no payload).
constexpr const char *PROBE_NAME_GENERAL_INFO3 = "general_info3";    ///< Q2: create_general_info3().
constexpr const char *PROBE_NAME_PRIVATE2 = "private2";              ///< Q3 long form: create_private2_read().
constexpr const char *PROBE_NAME_PRIVATE2_SHORT = "private2_short";  ///< Q3 short form: create_private2_read().
constexpr const char *PROBE_NAME_STATUS_MP_FP = "status_mp_fp";      ///< create_status_mp_fp_read() (no index).
constexpr const char *PROBE_NAME_STATUS_FP_HIGH =
    "status_fp_high";  ///< create_status_mp_fp_read() with FPI1 0x00 and the index as the FPI2 bitmap.
constexpr const char *PROBE_NAME_LIMITATION =
    "limitation";  ///< create_limitation_status_read(); index 0 = minimum, 1 = maximum.
/// Highest `limitation` index: the two limit types of the KLF 200 API's get-limitation command
/// (LimitationType numbering). The index is never the on-air selector byte.
constexpr uint8_t PROBE_LIMITATION_MAX_INDEX = 1;
constexpr uint8_t PROBE_LIMITATION_INDEX_MINIMUM = 0;  ///< `limitation` index that reads the resulting minimum.
constexpr const char *PROBE_NAME_SUBSCRIBE_EVENT =
    "subscribe_event";  ///< create_subscribe_event(); index 0 = battery level event, 1 = local sensor event.
constexpr const char *PROBE_NAME_READ_OBJECT =
    "read_object";  ///< Data-transport read of one device object (ADR 0062); index = TRANSFER_RECIPES row.
constexpr const char *PROBE_NAME_REGISTER_00 =
    "register_00";  ///< Read of register 0x00<index> over CMD_WRITE_PRIVATE (read direction only).
constexpr const char *PROBE_NAME_REGISTER_01 =
    "register_01";  ///< Read of register 0x01<index> over CMD_WRITE_PRIVATE (read direction only).
constexpr const char *PROBE_NAME_EXECUTE_PRIORITY =
    "execute_priority";  ///< create_execute_stop_at_priority(); index = ACEI priority level 2 to 7.
constexpr const char *PROBE_NAME_LIMITATION_ENTRY =
    "limitation_entry";  ///< create_limitation_entry_read(); index = one of the three selectors a remote was heard
                         ///< using.
constexpr const char *PROBE_NAME_PRIORITY_LEVEL =
    "priority_level";  ///< create_priority_level_request(); index = priority level 2 to 7.
/// Bytes of a register request that a `0x21` answer repeats: `0C 60 <hi> <lo>`.
constexpr uint8_t PROBE_REGISTER_HEADER_LENGTH = 4;
constexpr uint8_t PROBE_REGISTER_HIGH_00 = 0x00;  ///< High register byte of `register_00`; family untested.
constexpr uint8_t PROBE_REGISTER_HIGH_01 =
    0x01;  ///< High register byte of `register_01`; the family climate support reads.
/// Highest `read_object` index: the last row of TRANSFER_RECIPES.
constexpr uint8_t PROBE_READ_OBJECT_MAX_INDEX = TRANSFER_RECIPES.size() - 1;
/// Data bytes per log line when `read_object` prints what it read (short enough for the log's line limit).
constexpr uint8_t PROBE_READ_OBJECT_LOG_BYTES_PER_LINE = 24;
/// "object 0xNNNN class NNN handle 0xNN status NNN length NNNNN" plus the terminator.
constexpr size_t PROBE_READ_OBJECT_HEADER_BUFFER_SIZE = 72;
/// "event 0xNNNN, NNN data bytes" plus the terminator.
constexpr size_t PROBE_EVENT_HEADER_BUFFER_SIZE = 40;
/// Highest `subscribe_event` index: one per allowlisted event id. The index is never the on-air event id.
constexpr uint8_t PROBE_SUBSCRIBE_EVENT_MAX_INDEX = 1;
constexpr uint8_t PROBE_SUBSCRIBE_EVENT_INDEX_BATTERY = 0;  ///< `subscribe_event` index for EVENT_BATTERY_LEVEL_CHANGE.
constexpr const char *PROBE_NAME_UNSUBSCRIBE_EVENT =
    "unsubscribe_event";  ///< create_unsubscribe_event(); same index mapping as `subscribe_event`.
/// Function IDs the extended-shape probes hold fixed. Production software elsewhere describes
/// these two as a battery read; on real hardware (17 solar devices plus our own mains motors)
/// the *short* 3-byte form at these IDs returned position-family values, never a charge value.
/// The extended 4-byte shape at these IDs has never been sent by anything.
constexpr uint8_t PROBE_EXT_FUNCTION_ID_06 = 0x06;
constexpr uint8_t PROBE_EXT_FUNCTION_ID_09 = 0x09;
/// Function ID `private_fn_sub` holds fixed while `index` walks the second payload byte.
constexpr uint8_t PROBE_PRIVATE_FN_SUB_FUNCTION_ID = 0x09;
/// Extended-CMD_PRIVATE selector "status_ext" probes: the field-observed, never-decoded 0x80.
/// Selector 0x20 (tilt) already has a permanent builder/action (create_get_status_tilt()) and is
/// not part of this probe.
constexpr uint8_t PROBE_STATUS_EXT_SELECTOR = 0x80;
/// Bound on probe_sweep()'s index range — this transmits on a shared ISM band to what may be a
/// battery device; an unbounded sweep is antisocial and would keep the device awake needlessly.
constexpr uint8_t PROBE_SWEEP_MAX_INDICES = 16;
/// Spacing between probe_sweep() indices. Sweep steps are sequential and blocking, so they never
/// overlap regardless of this value; it exists for ISM-band duty cycling and to give a battery
/// device real idle time between reads.
constexpr uint32_t PROBE_SWEEP_DELAY_MS = 1000;

/// @brief Uniform wrapper signature every probe builder is adapted to, so PROBE_TABLE below can
/// hold one function-pointer type regardless of each create_*() builder's own parameter list.
/// `low_power` is the target device's YAML-declared power class, forwarded to each builder so a
/// probe to an always-alive device is shaped like one — the diagnostic subsystem has to work on
/// the very device class a silent-device investigation reaches for it.
using ProbeBuilderFn = bool (*)(IoFrame &, const uint8_t *, const uint8_t *, uint8_t index, bool low_power);

bool build_probe_private_fn(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  return create_private_function(f, own, dst, low_power, index);
}
bool build_probe_private_fn_sub(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  return create_private_function(f, own, dst, low_power, PROBE_PRIVATE_FN_SUB_FUNCTION_ID, index);
}
bool build_probe_status_ext(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  return create_get_status_extended(f, own, dst, low_power, PROBE_STATUS_EXT_SELECTOR, index);
}
bool build_probe_status_ext_fn6(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  return create_get_status_extended(f, own, dst, low_power, PROBE_STATUS_EXT_SELECTOR, index, PROBE_EXT_FUNCTION_ID_06);
}
bool build_probe_status_ext_fn9(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  return create_get_status_extended(f, own, dst, low_power, PROBE_STATUS_EXT_SELECTOR, index, PROBE_EXT_FUNCTION_ID_09);
}
bool build_probe_get_info1(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t /*index*/, bool low_power) {
  return create_get_info1(f, own, dst, low_power);
}
bool build_probe_get_info2(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t /*index*/, bool low_power) {
  return create_get_info2(f, own, dst, low_power);
}
bool build_probe_general_info3(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t /*index*/, bool low_power) {
  return create_general_info3(f, own, dst, low_power);
}
bool build_probe_private2_long(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  return create_private2_read(f, own, dst, index, /*long_form=*/true, low_power);
}
bool build_probe_private2_short(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  return create_private2_read(f, own, dst, index, /*long_form=*/false, low_power);
}
bool build_probe_status_mp_fp(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t /*index*/, bool low_power) {
  return create_status_mp_fp_read(f, own, dst, low_power);
}
/// `status_fp_high`: main parameter plus the FP9-FP16 selected by the index bitmap. The builder itself
/// refuses an empty or oversized selection, so the probe stays safe without probe_device()'s index_valid gate.
bool build_probe_status_fp_high(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  return create_status_mp_fp_read(f, own, dst, low_power, /*fpi1=*/0x00, /*fpi2=*/index);
}

/// True when `bitmap` selects between 1 and STATUS_MP_FP_PARAM_COUNT parameters.
bool status_fp_high_bitmap_valid(uint8_t bitmap) {
  uint8_t bits = 0;
  for (uint8_t v = bitmap; v != 0; v >>= 1)
    bits += v & 1U;
  return bits >= 1 && bits <= STATUS_MP_FP_PARAM_COUNT;
}

bool build_probe_limitation(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  if (index > PROBE_LIMITATION_MAX_INDEX) {
    return false;  // Unreachable through probe_device()/probe_sweep(), which gate on max_index.
  }
  const LimitationType type =
      index == PROBE_LIMITATION_INDEX_MINIMUM ? LimitationType::MINIMUM : LimitationType::MAXIMUM;
  return create_limitation_status_read(f, own, dst, type, low_power);
}

/// Maps the `subscribe_event` index onto an allowlisted event id; the id itself is checked again by
/// create_subscribe_event().
bool build_probe_subscribe_event(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  if (index > PROBE_SUBSCRIBE_EVENT_MAX_INDEX)
    return false;  // Unreachable through probe_device(), which gates on max_index.
  const uint16_t event = index == PROBE_SUBSCRIBE_EVENT_INDEX_BATTERY ? EVENT_BATTERY_LEVEL_CHANGE : EVENT_LOCAL_SENSOR;
  return create_subscribe_event(f, own, dst, event, low_power);
}

/// The `subscribe_event` index mapping, for the unsubscribe request; create_unsubscribe_event()
/// checks the id again.
bool build_probe_unsubscribe_event(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  if (index > PROBE_SUBSCRIBE_EVENT_MAX_INDEX)
    return false;  // Unreachable through probe_device(), which gates on max_index.
  const uint16_t event = index == PROBE_SUBSCRIBE_EVENT_INDEX_BATTERY ? EVENT_BATTERY_LEVEL_CHANGE : EVENT_LOCAL_SENSOR;
  return create_unsubscribe_event(f, own, dst, event, low_power);
}

/// Shared body of the register probes: frames a read of register `<reg_hi><index>`. The payload comes from
/// encode_private_register_read(), which cannot produce the write direction, so no probe input can put a
/// register write on the air (ADR 0063).
bool build_probe_register_read(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t reg_hi, uint8_t index,
                               bool low_power) {
  uint8_t payload[PRIVATE_REGISTER_PAYLOAD_MAX_SIZE];
  const size_t payload_len = encode_private_register_read(reg_hi, index, payload);
  return create_write_private(f, own, dst, low_power, payload, payload_len);
}

bool build_probe_register_00(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  return build_probe_register_read(f, own, dst, PROBE_REGISTER_HIGH_00, index, low_power);
}

bool build_probe_register_01(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  return build_probe_register_read(f, own, dst, PROBE_REGISTER_HIGH_01, index, low_power);
}

/// A STOP at the ACEI level given as the index; levels 0 and 1 are refused by probe_priority_level_valid().
bool build_probe_execute_priority(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  return create_execute_stop_at_priority(f, own, dst, low_power, index);
}

/// The longer limitation read; the index is the selector byte itself, one of the three heard on the air. The builder
/// refuses any other byte, so the probe stays safe without probe_device()'s index_valid gate.
bool build_probe_limitation_entry(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  return create_limitation_entry_read(f, own, dst, index, low_power);
}

/// A priority-level request (0x19) with the level given as the index.
bool build_probe_priority_level(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t index, bool low_power) {
  return create_priority_level_request(f, own, dst, low_power, index);
}

/// The index of `execute_priority` and `priority_level` is a level the probe names: never a protection level (0, 1).
bool probe_priority_level_valid(uint8_t level) { return level >= PRIORITY_PROBE_MIN_LEVEL; }

/// @brief One row per probe_device()/probe_sweep() `probe` argument value.
///
/// A row names the fields it sets; every field after `sweepable` defaults to the plain case (an
/// unbounded index that the probe needs, no register gate), so a row states only what it changes.
/// Rows list their fields in declaration order (C++20 designated initializers).
struct ProbeDescriptor {
  // --- Required: no default, so a row that leaves one out fails the host build
  // (-Wmissing-field-initializers under -Werror). ---
  const char *name;
  /// Frames the probe's one request. Null only for `read_object` (`reads_blocks`), which runs a whole
  /// TransferSession instead of one frame.
  ProbeBuilderFn builder;
  /// False for a probe that changes state in the device (ADR 0060), or whose index is a bitmap rather
  /// than an ordinal: probe_sweep() refuses it. Required so a new state-changing probe is never swept
  /// because its author forgot a line. It decides only for probes that take an index: probe_sweep()
  /// refuses a probe without one through `needs_index` either way.
  bool sweepable;

  // --- Optional: a default stands for the plain case. ---
  /// Wording for the rejection when an index exceeds `max_index` or fails `index_valid`. Set exactly when
  /// the index is bounded or has a bitmap check (probe_table_consistent()); null for an unbounded index.
  const char *index_help{nullptr};
  bool needs_index{true};        ///< False for the probes whose builders take no index/selector ("general_info3",
                                 ///< "get_info1", "get_info2", "status_mp_fp").
  uint8_t max_index{UINT8_MAX};  ///< Highest index the probe accepts; the full byte range when `index_help` is null.
  /// True for `read_object`: the index is `<index>[:<offset>]` and the probe runs a whole TransferSession
  /// (open, blocks, close) instead of one frame.
  bool reads_blocks{false};
  /// True for the register probes: refused unless device_accepts_register_probe() holds for the target.
  bool register_read{false};
  /// Optional check of the parsed index beyond max_index (a bitmap index); false is reported with
  /// index_out_of_range_message().
  bool (*index_valid)(uint8_t){nullptr};
};

/// @brief The full set of probes probe_device()/probe_sweep() can dispatch to.
///
/// Single source of truth for probe names. Adding, removing, or renaming a probe is a one-line
/// change here rather than a change to both probe_device()'s dispatch and its "index must be..."
/// error message. Deliberately has no "unknown4a" row -- see ADR 0024.
constexpr ProbeDescriptor PROBE_TABLE[] = {
    {.name = PROBE_NAME_PRIVATE_FN, .builder = build_probe_private_fn, .sweepable = true},
    {.name = PROBE_NAME_PRIVATE_FN_SUB, .builder = build_probe_private_fn_sub, .sweepable = true},
    {.name = PROBE_NAME_STATUS_EXT, .builder = build_probe_status_ext, .sweepable = true},
    {.name = PROBE_NAME_STATUS_EXT_FN6, .builder = build_probe_status_ext_fn6, .sweepable = true},
    {.name = PROBE_NAME_STATUS_EXT_FN9, .builder = build_probe_status_ext_fn9, .sweepable = true},
    {.name = PROBE_NAME_GET_INFO1, .builder = build_probe_get_info1, .sweepable = true, .needs_index = false},
    {.name = PROBE_NAME_GET_INFO2, .builder = build_probe_get_info2, .sweepable = true, .needs_index = false},
    {.name = PROBE_NAME_GENERAL_INFO3, .builder = build_probe_general_info3, .sweepable = true, .needs_index = false},
    {.name = PROBE_NAME_PRIVATE2, .builder = build_probe_private2_long, .sweepable = true},
    {.name = PROBE_NAME_PRIVATE2_SHORT, .builder = build_probe_private2_short, .sweepable = true},
    {.name = PROBE_NAME_STATUS_MP_FP, .builder = build_probe_status_mp_fp, .sweepable = true, .needs_index = false},
    // The FP9-FP16 twin of status_mp_fp: the index is the FPI2 bitmap, not an ordinal, so it is not swept.
    {.name = PROBE_NAME_STATUS_FP_HIGH,
     .builder = build_probe_status_fp_high,
     .sweepable = false,
     .index_help = "FP9-FP16 bitmap, bit 7 = FP9 ... bit 0 = FP16, at most 7 bits (e.g. 0x43 = FP10, FP15, FP16)",
     .index_valid = status_fp_high_bitmap_valid},
    {.name = PROBE_NAME_LIMITATION,
     .builder = build_probe_limitation,
     .sweepable = true,
     .index_help = "index 0 (minimum) or 1 (maximum)",
     .max_index = PROBE_LIMITATION_MAX_INDEX},
    // The two probes that change device state (ADR 0060): one stores a subscription, the other is an
    // untested guess at removing one. Hence the two-event allowlist behind the index, and no sweeping.
    {.name = PROBE_NAME_SUBSCRIBE_EVENT,
     .builder = build_probe_subscribe_event,
     .sweepable = false,
     .index_help = "index 0 (battery level event 0x2001) or 1 (local sensor event 0x2005)",
     .max_index = PROBE_SUBSCRIBE_EVENT_MAX_INDEX},
    {.name = PROBE_NAME_UNSUBSCRIBE_EVENT,
     .builder = build_probe_unsubscribe_event,
     .sweepable = false,
     .index_help = "index 0 (battery level event 0x2001) or 1 (local sensor event 0x2005)",
     .max_index = PROBE_SUBSCRIBE_EVENT_MAX_INDEX},
    // The data-transport read (ADR 0062): a multi-frame session that changes nothing in the device but a transfer
    // handle that the probe closes again. A sweep walks the offsets of one row, not the rows.
    {.name = PROBE_NAME_READ_OBJECT,
     .builder = nullptr,
     .sweepable = true,
     .index_help = "index 0 (actuator capacity 0x8100), 1 (actuator state 0x8103), 2 (name record 0x8003), 3 (general "
                   "info 1, 0x8001), 4 (general info 2, 0x8002), 5 to 29 (further objects), 30 (Atlantic heat "
                   "pump entry, with an offset), 31 (Atlantic boiler entry, with an offset) or 32 (Atlantic boiler "
                   "gas counter entry, with an offset), see the diagnostic probes documentation",
     .max_index = PROBE_READ_OBJECT_MAX_INDEX,
     .reads_blocks = true},
    // The register reads (ADR 0063): one CMD_WRITE_PRIVATE frame in the read direction, for register-protocol
    // heaters and domestic hot water devices only. Read-only, so they sweep like the other single-frame probes.
    {.name = PROBE_NAME_REGISTER_00, .builder = build_probe_register_00, .sweepable = true, .register_read = true},
    {.name = PROBE_NAME_REGISTER_01, .builder = build_probe_register_01, .sweepable = true, .register_read = true},
    // A STOP at a chosen priority level: a command, so never swept. On a resting cover it moves nothing; what it
    // learns is whether the device takes a command at that level (a wired A/M switch on M refuses level 7).
    {.name = PROBE_NAME_EXECUTE_PRIORITY,
     .builder = build_probe_execute_priority,
     .sweepable = false,
     .index_help = "ACEI priority level 2 (user_high) to 7 (auto_default); 0 and 1 are protection levels",
     .max_index = ACEI_LEVEL_AUTO_DEFAULT,
     .index_valid = probe_priority_level_valid},
    // A priority-level request (0x19): its one data byte is the level. Not swept: only devices with no lock active
    // have answered it (with an error answer), so it is not known to be a pure read.
    {.name = PROBE_NAME_PRIORITY_LEVEL,
     .builder = build_probe_priority_level,
     .sweepable = false,
     .index_help = "priority level 2 (user_high) to 7 (auto_default); 0 and 1 are protection levels",
     .max_index = ACEI_LEVEL_AUTO_DEFAULT,
     .index_valid = probe_priority_level_valid},
    // The remote's longer limitation read: the index is the selector byte, one of the three heard from a remote. Not
    // swept: no window has been seen answering the hub's request, and a sweep would walk indices that are refused.
    {.name = PROBE_NAME_LIMITATION_ENTRY,
     .builder = build_probe_limitation_entry,
     .sweepable = false,
     .index_help = "selector 0, 1 or 0x40, the three a VELUX KLR 200 remote was heard sending",
     .max_index = LIMITATION_ENTRY_SELECTOR_HEARD_40,
     .index_valid = is_limitation_entry_selector},
};
constexpr uint8_t PROBE_TABLE_SIZE = std::size(PROBE_TABLE);

/// @brief True when every row has `index_help` exactly when its index is bounded below UINT8_MAX or has a
/// bitmap check, so index_out_of_range_message() never has to describe an index without help text.
consteval bool probe_table_consistent() {
  return std::ranges::all_of(PROBE_TABLE, [](const ProbeDescriptor &row) {
    const bool restricted = row.max_index < UINT8_MAX || row.index_valid != nullptr;
    return restricted == (row.index_help != nullptr);
  });
}
static_assert(probe_table_consistent(), "a probe row has index_help exactly when its index is restricted");

/// @brief Look up a probe by name.
/// @return Pointer into PROBE_TABLE, or nullptr if `probe` names none of its rows.
const ProbeDescriptor *find_probe_descriptor(const std::string &probe) {
  for (const auto &descriptor : PROBE_TABLE) {
    if (probe == descriptor.name)
      return &descriptor;
  }
  return nullptr;
}

/// @brief The error message probe_device()/probe_sweep() report for an unrecognized `probe`
/// argument, built from PROBE_TABLE so the list of names can never drift out of sync with it.
std::string unknown_probe_message(const std::string &probe) {
  std::string names;
  for (uint8_t i = 0; i < PROBE_TABLE_SIZE; i++) {
    if (i > 0)
      names += (i + 1 == PROBE_TABLE_SIZE) ? ", or " : ", ";
    names += PROBE_TABLE[i].name;
  }
  return "unknown probe \"" + probe + "\" (expected " + names + ")";
}

/// @brief The error message for an index above a probe's max_index (probe_device() and probe_sweep()).
std::string index_out_of_range_message(const ProbeDescriptor &descriptor) {
  return "probe \"" + std::string(descriptor.name) + "\" takes " + descriptor.index_help;
}

/// @brief True when `index` is within the probe's max_index and passes its optional bitmap check.
bool probe_index_in_range(const ProbeDescriptor &descriptor, uint8_t index) {
  if (index > descriptor.max_index)
    return false;
  return descriptor.index_valid == nullptr || descriptor.index_valid(index);
}

/// @brief Shared probe-name lookup for probe_device()/probe_sweep(): returns the descriptor, or
/// nullptr after writing the "unknown probe" message into @p result. The device-resolution and
/// index-parse steps stay per-method: probe_device keeps the resolved device (for the moving
/// check and node_id), probe_sweep discards it, and one parses a single index while the other
/// parses a first/last range.
const ProbeDescriptor *resolve_probe_descriptor(const std::string &probe, ManagementActionResult &result) {
  const ProbeDescriptor *descriptor = find_probe_descriptor(probe);
  if (descriptor == nullptr)
    result.message = unknown_probe_message(probe);
  return descriptor;
}

/// Space-separated hex of data[first, end).
std::string hex_range(const uint8_t *data, uint16_t first, uint16_t end) {
  std::string out;
  for (uint16_t i = first; i < end; i++) {
    if (i > first)
      out += ' ';
    out += format_hex_byte(data[i]);
  }
  return out;
}

/// @brief Parse an unsigned number argument of at most @p max.
///
/// Accepts both a bare decimal string ("6") and a "0x"-prefixed hex string ("0x06") — the two
/// shapes a Home Assistant user is likely to type when copying a value out of a captured frame
/// dump. Rejects anything else (empty string, trailing garbage, out-of-range value) rather than
/// silently defaulting to 0, since a wrong value silently sent as 0 would misrepresent what was
/// actually probed.
/// @param text Argument as received from the native API call.
/// @param max Largest accepted value.
/// @param out Parsed value on success; left untouched on failure.
/// @return true if `text` is exactly one well-formed number of at most `max`.
bool parse_probe_number(const std::string &text, uint32_t max, uint32_t &out) {
  if (text.empty())
    return false;
  // A leading "0" followed by another digit (e.g. "010") is valid octal to strtoul() below and
  // would silently probe a different value than a user copying one out of a hex dump
  // intended -- reject it explicitly rather than relying on strtoul()'s octal parsing, which only
  // rejects the invalid-octal-digit cases ("08", "09"), not the valid ones.
  if (text.size() > 1 && text[0] == '0' && text[1] != 'x' && text[1] != 'X')
    return false;
  errno = 0;
  // NOLINTNEXTLINE(misc-const-correctness): strtoul()/strtof() take a `char **` end pointer.
  char *end = nullptr;
  // Base 0: strtoul() itself recognizes a "0x"/"0X" prefix as hex and a bare "0" as decimal
  // zero, which is exactly the "6" / "0x06" / "0" shape probes need to accept.
  const uint32_t value = std::strtoul(text.c_str(), &end, 0);
  if (end != text.c_str() + text.size())
    return false;
  if (errno == ERANGE || value > max)
    return false;
  out = value;
  return true;
}

/// @brief Parse a probe_device()/probe_sweep() index argument into a byte (see parse_probe_number()).
bool parse_probe_index(const std::string &text, uint8_t &out) {
  uint32_t value = 0;
  if (!parse_probe_number(text, std::numeric_limits<uint8_t>::max(), value))
    return false;
  out = static_cast<uint8_t>(value);
  return true;
}

/// @brief Split a `read_object` index `<index>[:<offset>]` into its recipe row and offset.
///
/// The offset defaults to 0, the only offset of every probe object. Writes the reason into @p result.message
/// when a part is malformed; whether the row or the offset exists is checked by the caller.
/// @return true when both parts are well-formed numbers.
bool parse_read_object_index(const std::string &text, uint8_t &index_out, uint16_t &offset_out,
                             ManagementActionResult &result) {
  const size_t colon = text.find(':');
  if (!parse_probe_index(text.substr(0, colon), index_out)) {
    result.message = "index must be a decimal or 0x-prefixed byte value (0-255), optionally followed by :<offset>";
    return false;
  }
  offset_out = 0;
  if (colon == std::string::npos)
    return true;
  uint32_t offset = 0;
  if (!parse_probe_number(text.substr(colon + 1), std::numeric_limits<uint16_t>::max(), offset)) {
    result.message = "the offset after the colon must be a decimal or 0x-prefixed 16-bit value (0-65535)";
    return false;
  }
  offset_out = static_cast<uint16_t>(offset);
  return true;
}

/// @brief "0x" followed by @p value as four hex digits.
std::string format_hex_word(uint16_t value) {
  return "0x" + format_hex_byte(static_cast<uint8_t>(value >> BITS_PER_BYTE)) +
         format_hex_byte(static_cast<uint8_t>(value));
}

/// @brief The error message for an offset that the recipe of a `read_object` index does not allow.
std::string offset_not_allowed_message(uint8_t index, const TransferRecipe &recipe) {
  std::string message = "read_object index " + std::to_string(index);
  if (recipe.offsets.empty())
    return message + " reads at offset 0 only";
  message += " takes one of the offsets";
  for (const uint16_t offset : recipe.offsets) {
    message += " " + format_hex_word(offset);
  }
  return message;
}

/// A register read means something only to a register-protocol device; a cover, light or lock has no such register
/// and is not sent the frame. By kind, not by name: IoDevice has no manufacturer. Terminal, because the kind does
/// not change partway through a sweep.
bool register_probe_refused(const ProbeDescriptor &descriptor, const IoDevice &dev, const std::string &probe,
                            ManagementActionResult &result) {
  if (!descriptor.register_read || device_accepts_register_probe(dev.type, dev.subtype))
    return false;
  result.message = "probe \"" + probe +
                   "\" reads registers and only applies to a register-protocol heater or a domestic hot water "
                   "device; this device is neither";
  result.terminal_refusal = true;
  return true;
}

/// Reports what a register probe drew back (nothing for any other probe). A `0x21` that repeats the request's `0C 60
/// <hi> <lo>` header splits the value off it into `result.decoded` and the message; the bytes are not interpreted,
/// because what a register holds is what the probe exists to find out. Always logs one line: device, register, outcome.
void report_register_reply(const ProbeDescriptor &descriptor, const IoFrame &request, const IoFrame &response,
                           const std::string &probe, ManagementActionResult &result) {
  if (!descriptor.register_read)
    return;
  const bool echoed = response.cmd == CMD_WRITE_PRIVATE_ACK && response.data_len >= PROBE_REGISTER_HEADER_LENGTH &&
                      std::memcmp(response.data, request.data, PROBE_REGISTER_HEADER_LENGTH) == 0;
  if (echoed) {
    std::string value;
    for (uint8_t i = PROBE_REGISTER_HEADER_LENGTH; i < response.data_len; i++)
      value += (i == PROBE_REGISTER_HEADER_LENGTH ? "" : " ") + format_hex_byte(response.data[i]);
    result.decoded = "value: " + value;
    result.message += " [" + result.decoded + "]";
  }
  ESP_LOGI(detail::TAG, "%s register 0x%02X%02X on %s: %s", probe.c_str(), request.data[2], request.data[3],
           result.device_id.c_str(), echoed ? result.decoded.c_str() : command_name(response.cmd));
}

/// @brief Parse and check the `index` argument of probe_device() against the probe's row.
///
/// A `read_object` index is `<row>[:<offset>]`, with the offset checked against the row's recipe; every other probe
/// takes a byte, or nothing. Writes the reason into @p result.message when the index is refused.
/// @param[out] index_out The parsed index (0 for a probe without one).
/// @param[out] offset_out The parsed `read_object` offset (0 otherwise).
/// @return true when the probe may be sent.
bool resolve_probe_index(const ProbeDescriptor &descriptor, const std::string &text, uint8_t &index_out,
                         uint16_t &offset_out, ManagementActionResult &result) {
  if (descriptor.reads_blocks) {
    if (!parse_read_object_index(text, index_out, offset_out, result))
      return false;
  } else if (descriptor.needs_index && !parse_probe_index(text, index_out)) {
    result.message = "index must be a decimal or 0x-prefixed byte value (0-255)";
    return false;
  }
  if (descriptor.needs_index && !probe_index_in_range(descriptor, index_out)) {
    result.message = index_out_of_range_message(descriptor);
    return false;
  }
  if (descriptor.reads_blocks && !transfer_recipe_allows_offset(TRANSFER_RECIPES[index_out], offset_out)) {
    result.message = offset_not_allowed_message(index_out, TRANSFER_RECIPES[index_out]);
    return false;
  }
  return true;
}

/// @brief One probe_device() call of a sweep: the index argument it gets and the label its report line carries.
struct SweepStep {
  std::string index;  ///< The `index` argument of probe_device().
  std::string label;  ///< Rendered after "index=" in the report line.
};

/// @brief Plan the sweep of an ordinary probe: one step per index from `first_index` to `last_index`.
///
/// Writes the reason into @p result.message when the range is malformed, past the probe's max_index or wider than
/// PROBE_SWEEP_MAX_INDICES.
/// @return true when @p steps and the two labels (the range's ends, as shown in the report) are filled.
bool plan_index_sweep(const ProbeDescriptor &descriptor, const std::string &first_index, const std::string &last_index,
                      std::vector<SweepStep> &steps, std::string &first_label, std::string &last_label,
                      ManagementActionResult &result) {
  uint8_t first = 0;
  uint8_t last = 0;
  if (!parse_probe_index(first_index, first) || !parse_probe_index(last_index, last)) {
    result.message = "first_index/last_index must be decimal or 0x-prefixed byte values (0-255)";
    return false;
  }
  if (last < first) {
    result.message = "last_index must be >= first_index";
    return false;
  }
  if (last > descriptor.max_index) {
    result.message = index_out_of_range_message(descriptor);
    return false;
  }
  const uint32_t span = static_cast<uint32_t>(last) - first + 1;
  if (span > PROBE_SWEEP_MAX_INDICES) {
    result.message =
        "sweep range too wide: " + std::to_string(span) + " indices, max " + std::to_string(PROBE_SWEEP_MAX_INDICES);
    return false;
  }
  for (uint32_t idx = first; idx <= last; idx++)
    steps.push_back({std::to_string(idx), "0x" + format_hex_byte(static_cast<uint8_t>(idx))});
  first_label = "0x" + format_hex_byte(first);
  last_label = "0x" + format_hex_byte(last);
  return true;
}

/// @brief Plan the sweep of `read_object`: one step per offset of one recipe row between the two ends.
///
/// Both ends name the same row, `<row>[:<offset>]`: a missing first offset is 0 and a missing last offset is the
/// highest offset there is, so `3` and `3` sweep every offset of row 3. Only offsets the row allows become steps.
/// @return true when @p steps and the two labels are filled.
bool plan_offset_sweep(const ProbeDescriptor &descriptor, const std::string &first_index, const std::string &last_index,
                       std::vector<SweepStep> &steps, std::string &first_label, std::string &last_label,
                       ManagementActionResult &result) {
  uint8_t first_row = 0;
  uint8_t last_row = 0;
  uint16_t first_offset = 0;
  uint16_t last_offset = 0;
  if (!parse_read_object_index(first_index, first_row, first_offset, result) ||
      !parse_read_object_index(last_index, last_row, last_offset, result))
    return false;
  if (last_index.find(':') == std::string::npos)
    last_offset = std::numeric_limits<uint16_t>::max();
  if (first_row != last_row) {
    result.message = "a read_object sweep walks the offsets of one row: first_index and last_index must name the same "
                     "row (<row>:<first offset> and <row>:<last offset>)";
    return false;
  }
  if (!probe_index_in_range(descriptor, first_row)) {
    result.message = index_out_of_range_message(descriptor);
    return false;
  }
  if (last_offset < first_offset) {
    result.message = "the last offset must be >= the first offset";
    return false;
  }
  const TransferRecipe &recipe = TRANSFER_RECIPES[first_row];
  std::vector<uint16_t> offsets;
  if (recipe.offsets.empty()) {
    if (first_offset == 0)
      offsets.push_back(0);
  } else {
    for (const uint16_t offset : recipe.offsets) {
      if (offset >= first_offset && offset <= last_offset)
        offsets.push_back(offset);
    }
  }
  if (offsets.empty()) {
    result.message = offset_not_allowed_message(first_row, recipe) + ", none of them in the range";
    return false;
  }
  if (offsets.size() > PROBE_SWEEP_MAX_INDICES) {
    result.message = "sweep range too wide: " + std::to_string(offsets.size()) + " offsets, max " +
                     std::to_string(PROBE_SWEEP_MAX_INDICES);
    return false;
  }
  const std::string row_label = "0x" + format_hex_byte(first_row) + ":";
  for (const uint16_t offset : offsets)
    steps.push_back({std::to_string(first_row) + ":" + std::to_string(offset), row_label + format_hex_word(offset)});
  first_label = steps.front().label;
  last_label = steps.back().label;
  return true;
}

}  // namespace

DiagnosticProbes::DiagnosticProbes(const uint8_t *node_id, ExchangeEngine &engine, DeviceRegistry &registry,
                                   const bool *initialized, DiagnosticProbesHub hub)
    : node_id_(node_id), engine_(engine), registry_(registry), initialized_(initialized), hub_(std::move(hub)) {}

ManagementActionResult DiagnosticProbes::probe_device(const std::string &device_id, const std::string &probe,
                                                      const std::string &index) {
  // resolve_management_device() reassigns its `result` argument wholesale (via make_management_result()),
  // so it must write into its own object rather than the one already carrying probe_name/index --
  // matches probe_sweep()'s resolve_result pattern below.
  ManagementActionResult resolve_result;
  auto *dev =
      resolve_management_device(MANAGEMENT_ACTION_PROBE_DEVICE, device_id, *initialized_, registry_, resolve_result);
  if (dev == nullptr) {
    resolve_result.probe_name = probe;
    resolve_result.probe_index = index;
    return resolve_result;
  }

  ManagementActionResult result = resolve_result;
  result.probe_name = probe;
  result.probe_index = index;

  if (!hub_.probes_enabled()) {
    result.message = DIAGNOSTIC_PROBES_DISABLED_MESSAGE;
    result.terminal_refusal = true;
    return result;
  }
  // An unknown frame into a mid-transaction device state machine is the one avoidable way a
  // read-shaped probe could cause harm.
  if (!effective_is_stopped(*dev)) {
    result.message = "device is moving; refusing to probe mid-transaction";
    result.terminal_refusal = true;
    return result;
  }

  const ProbeDescriptor *descriptor = resolve_probe_descriptor(probe, result);
  if (descriptor == nullptr)
    return result;

  if (register_probe_refused(*descriptor, *dev, probe, result))
    return result;

  uint8_t index_byte = 0;
  uint16_t offset = 0;
  if (!resolve_probe_index(*descriptor, index, index_byte, offset, result))
    return result;
  // The data-transport read is a whole session of its own, not one frame and its reply.
  if (descriptor->reads_blocks) {
    // A device serves one transfer at a time. The probe blocks the loop while it runs, so a scheduled read cannot
    // start a step in between; one already open is checked here, before anything is sent (ADR 0108). The refusal is
    // terminal: the reader cannot let go during a sweep either, so every remaining index would be refused alike.
    if (hub_.transfer_open_to(result.device_id)) {
      result.message = "a scheduled read of this device is in progress, try again in a moment";
      result.terminal_refusal = true;
      return result;
    }
    read_object_(*dev, probe, index_byte, offset, result);
    return result;
  }

  IoFrame request;
  if (!descriptor->builder(request, node_id_, dev->node_id, index_byte, dev->low_power)) {
    result.message = "failed to build probe request";
    return result;
  }
  if (request.cmd == CMD_SUBSCRIBE_EVENT && request.data_len == 3) {
    ESP_LOGI(detail::TAG, "%s %s %s event 0x%02X%02X (diagnostic)",
             request.data[0] == EVENT_SUBSCRIPTION_UNSUBSCRIBE ? "Unsubscribing" : "Subscribing",
             result.device_id.c_str(), request.data[0] == EVENT_SUBSCRIPTION_UNSUBSCRIBE ? "from" : "to",
             request.data[1], request.data[2]);
  }

  IoFrame response;
  // A probe exists to read back a payload, so -- like a status poll or name read, and unlike a
  // bare CMD_EXECUTE -- SUCCESS_UNCONFIRMED (device accepted the request but sent nothing back)
  // does not satisfy the caller here.
  const ExchangeOutcome outcome = engine_.send_and_receive(request, response, FREQ_CH2);
  if (outcome != ExchangeOutcome::SUCCESS_WITH_RESPONSE) {
    engine_.log_debug(result.device_id.c_str());
    result.message = outcome == ExchangeOutcome::SUCCESS_UNCONFIRMED
                         ? "device accepted the probe request but sent no response"
                         : "no reply after " + std::to_string(EXCHANGE_RETRY_COUNT) +
                               " attempts (device asleep, unreachable, or silently ignoring this opcode)";
    return result;
  }

  report_raw_reply_(probe, response, result);
  report_register_reply(*descriptor, request, response, probe, result);
  // The decode depends on the reply, not on which probe drew it, so any probe that happens to
  // draw a limitation reply reports it. Rendered, never applied: the device record is untouched.
  if (response.cmd == CMD_LIMITATION_STATUS_RESP) {
    result.decoded = detail::describe_limitation_reply(response);
    result.message += " [" + result.decoded + "]";
  } else if (response.cmd == CMD_PRIVATE2_RESP) {
    // Rendered beside the raw hex, never applied: the device record is untouched.
    result.decoded = detail::describe_stored_position_reply(response);
    result.message += " [" + result.decoded + "]";
  }
  return result;
}

void DiagnosticProbes::report_raw_reply_(const std::string &probe, const IoFrame &response,
                                         ManagementActionResult &result) const {
  // Report the raw reply, not an interpretation -- the whole point of a probe is that we do not
  // know what these bytes mean yet. This never touches a device record's status: DiagnosticProbes
  // holds no hub pointer, only the DiagnosticProbesHub calls, so a probe reply can never be
  // misread as a position update.
  uint8_t raw[FRAME_MAX_SIZE] = {0};
  const uint8_t raw_len = serialize(response, raw, sizeof(raw));
  char hex[FRAME_LOG_HEX_BUFFER_SIZE];
  render_frame_hex_redacted(raw, raw_len, hex, sizeof(hex));

  // Log through the same "io_capture" structured tag every other received frame uses
  // (log_component_capture(), log_helpers.h) rather than relying on IOHOME_FRAME_LOG -- that
  // build flag is opt-in (only set in the loopback/monitor configs under config/), and the
  // always-on receive path (process_received_packet_(), gated on !busy_) never sees a probe
  // reply at all, since the reply is consumed here, inside a blocking send_and_receive() call,
  // while busy_ is still true. Without this call a probe reply would only appear in the action's
  // hex message/event on a default build -- not a form scripts/corpus/ingest.py parses -- despite
  // the reply already having gone out over an authenticated, radio-verified exchange.
  detail::log_component_capture(hub_.radio(), "probe_rx", raw, raw_len, &response);

  result.success = true;
  result.has_response_cmd = true;
  result.response_cmd = response.cmd;
  result.response_hex = hex;
  result.message = "probe \"" + probe + "\" reply cmd=0x" + format_hex_byte(response.cmd) + " (" +
                   command_name(response.cmd) + ") hex=" + hex;
  // The status-reply table is a decoded part of the protocol, unlike the probe payload itself --
  // unlike the payload bytes, a result code is not something the probe exists to discover.
  if (response.cmd == CMD_ERROR_RESP && apply_error_response(response, result)) {
    result.message += " [" + command_result_text(result.result_code) + "]";
  }
  // A device event report (the answer a `subscribe_event` probe draws) is the first report of the
  // subscription: it goes on the "Last Device Event" sensor next to the later ones, and its header is
  // named. The event data stays raw: it is what the probe exists to collect.
  StatusUpdateEvent event;
  if (hub_.record_reply_event(response) && decode_status_update_event(response, event)) {
    char header[PROBE_EVENT_HEADER_BUFFER_SIZE];
    snprintf(header, sizeof(header), "event 0x%04X, %u data bytes", static_cast<unsigned>(event.event_id),
             static_cast<unsigned>(event.data_len));
    result.decoded = header;
    result.message += " [" + result.decoded + "]";
  }
}

void DiagnosticProbes::read_object_(const IoDevice &dev, const std::string &probe, uint8_t index, uint16_t offset,
                                    ManagementActionResult &result) {
  const TransferRecipe &recipe = TRANSFER_RECIPES[index];
  TransferSession session(recipe, offset);
  IoFrame request;
  IoFrame reply;
  // The answer to the last open the device answered: the open that open() and the decoded part describe. With a
  // recipe of several opens (a prepare open before the data open) it is the data open's answer, not the first one.
  IoFrame open_reply;
  bool have_open_reply = false;
  bool first_request = true;
  // Every request after the first waits the session's gap after the device's last answer (the hub's own exchange
  // has no pause of its own); a blocking loop, as every probe is (ADR 0013).
  while (session.next_request(node_id_, dev.node_id, dev.low_power, request)) {
    if (!first_request) {
      App.feed_wdt();
      delay(session.gap_before_request_ms());
    }
    const RecordedAnswer answer = hub_.exchange(result.device_id, request, reply);
    const bool answered = answer == RecordedAnswer::REPLY;
    if (answered && request.cmd == CMD_TRANSFER_OPEN) {
      open_reply = reply;
      have_open_reply = true;
    }
    first_request = false;
    session.on_answer(answered ? &reply : nullptr, answer == RecordedAnswer::ACCEPTED_NO_REPLY);
  }
  if (!have_open_reply) {
    result.message = session.outcome() == TransferOutcome::NO_DATA
                         ? "device accepted the probe request but sent no response"
                         : "no reply after " + std::to_string(EXCHANGE_RETRY_COUNT) +
                               " attempts (device asleep, unreachable, or silently ignoring this opcode)";
    return;
  }
  report_raw_reply_(probe, open_reply, result);
  // Anything but an open answer (an error frame, say) is already reported above.
  if (open_reply.cmd != CMD_TRANSFER_OPEN_RESP)
    return;
  // Decode the reported answer itself, so the decoded part never describes an earlier open (a well-formed prepare
  // answer) next to a malformed data-open answer.
  TransferOpenReply open;
  if (!decode_transfer_open_reply(open_reply, open)) {
    result.message += " [not a well-formed transfer-open answer]";
    return;
  }
  const TransferObject &object = recipe.opens.back().object;
  char head[PROBE_READ_OBJECT_HEADER_BUFFER_SIZE];
  snprintf(head, sizeof(head), "object 0x%04X class %u handle 0x%02X status %u length %u",
           static_cast<unsigned>(object.id), static_cast<unsigned>(object.object_class),
           static_cast<unsigned>(open.handle), static_cast<unsigned>(open.status), static_cast<unsigned>(open.length));
  result.decoded = head;
  result.message += " [" + result.decoded + "]";
  switch (session.outcome()) {
    case TransferOutcome::EMPTY:
      result.message +=
          open.status == TRANSFER_STATUS_NOTHING_TO_READ ? " [object is empty (status 7)]" : " [object is empty]";
      return;
    // Named apart because a scheduled read treats them apart (ADR 0102): a declined open is read again, a missing
    // object (error reply or status 3) or a hub-side refusal ends the reading until the next boot.
    case TransferOutcome::DECLINED:
      result.message += " [device declined the open]";
      return;
    case TransferOutcome::NO_SUCH_OBJECT:
      result.message += " [the device does not keep this object]";
      return;
    case TransferOutcome::REFUSED:
      result.message += " [the hub refused the open]";
      return;
    case TransferOutcome::TOO_LONG:
      result.message += " [longer than " + std::to_string(recipe.max_bytes) + " bytes, closed unread]";
      return;
    case TransferOutcome::MALFORMED:
    case TransferOutcome::NO_ANSWER:
      result.message += " [no usable answer to the open]";
      return;
    case TransferOutcome::NO_DATA:
      result.message += " [device accepted the open but sent no answer to it]";
      return;
    case TransferOutcome::READ:
    case TransferOutcome::INCOMPLETE:
    case TransferOutcome::ABANDONED:
      break;
  }

  const std::vector<uint8_t> &data = session.data();
  const auto have = static_cast<uint16_t>(data.size());
  const bool complete = session.outcome() == TransferOutcome::READ;
  const std::string hex = hex_range(data.data(), 0, have);
  result.response_hex = hex;
  ESP_LOGI(detail::TAG, "read_object %s object 0x%04X class %u: %u of %u bytes%s", result.device_id.c_str(),
           static_cast<unsigned>(object.id), static_cast<unsigned>(object.object_class), static_cast<unsigned>(have),
           static_cast<unsigned>(open.length), complete ? "" : " (incomplete)");
  // One log line per few bytes: the logger truncates long lines (512 bytes on hardware).
  for (uint16_t i = 0; i < have; i += PROBE_READ_OBJECT_LOG_BYTES_PER_LINE) {
    ESP_LOGI(detail::TAG, "  +%03X: %s", static_cast<unsigned>(i),
             hex_range(data.data(), i, std::min<uint16_t>(have, i + PROBE_READ_OBJECT_LOG_BYTES_PER_LINE)).c_str());
  }
  if (session.ended_on_accepted_silence())
    result.message += " [device accepted the last block request but sent no response]";
  result.message += (complete ? " data=" : " incomplete, data so far=") + hex;
}

ManagementActionResult DiagnosticProbes::probe_sweep(const std::string &device_id, const std::string &probe,
                                                     const std::string &first_index, const std::string &last_index) {
  ManagementActionResult result =
      make_management_result(MANAGEMENT_ACTION_PROBE_SWEEP, normalize_device_id_argument(device_id));
  result.probe_name = probe;

  // Validate the device and the probe name once, up front. Neither can start succeeding partway
  // through a range: an unregistered device or an unrecognized probe name fails identically for
  // every index, so without this check the loop below would run the full span and append the
  // same error line up to PROBE_SWEEP_MAX_INDICES times.
  ManagementActionResult resolve_result;
  if (resolve_management_device(MANAGEMENT_ACTION_PROBE_SWEEP, device_id, *initialized_, registry_, resolve_result) ==
      nullptr) {
    result.message = resolve_result.message;
    return result;
  }
  const ProbeDescriptor *descriptor = resolve_probe_descriptor(probe, result);
  if (descriptor == nullptr)
    return result;
  if (!descriptor->sweepable) {
    result.message = "probe \"" + probe + "\" cannot be swept; use probe_device";
    return result;
  }
  if (!descriptor->needs_index) {
    result.message = "probe \"" + probe + "\" takes no index; use probe_device";
    return result;
  }

  std::vector<SweepStep> steps;
  std::string first_label;
  std::string last_label;
  const bool planned =
      descriptor->reads_blocks
          ? plan_offset_sweep(*descriptor, first_index, last_index, steps, first_label, last_label, result)
          : plan_index_sweep(*descriptor, first_index, last_index, steps, first_label, last_label, result);
  if (!planned)
    return result;

  std::string report;
  uint32_t answered_count = 0;
  bool stopped_early = false;
  for (size_t i = 0; i < steps.size(); i++) {
    if (i != 0) {
      App.feed_wdt();
      delay(PROBE_SWEEP_DELAY_MS);
    }
    const ManagementActionResult step = probe_device(device_id, probe, steps[i].index);
    report += "index=" + steps[i].label + ": ";
    if (step.success) {
      answered_count++;
      report += "cmd=0x" + format_hex_byte(step.response_cmd) + " hex=" + step.response_hex;
      if (!step.decoded.empty()) {
        report += " [" + step.decoded + "]";
      }
      report += "\n";
    } else {
      report += step.message + "\n";
    }
    // terminal_refusal (diagnostic probes not enabled, device moving) applies to every remaining
    // index the same way it applied to this one -- stop rather than repeat it N more times. A
    // structured flag, not a search over `step.message`: probe_device() sets it explicitly, so
    // rewording a refusal message can never silently break this check.
    if (step.terminal_refusal) {
      report += "(stopping sweep: " + step.message + ")\n";
      stopped_early = true;
      break;
    }
  }

  // A sweep that ran its full requested range is a success even if nothing answered -- "no
  // device answered any index" is a valid, reportable outcome, the same philosophy
  // scan_paired_devices() uses for zero replies. A sweep cut short by a terminal refusal did not
  // complete what was asked of it and must not report success.
  result.success = !stopped_early;
  // Renders the same 0x-prefixed form as the report body, so the Home Assistant event carries the
  // swept range rather than a blank `index` field left over from the per-index probe_device()
  // results this loop discards.
  result.probe_index = first_label + "-" + last_label;
  result.message = "Sweep \"" + probe + "\" over [" + first_label + "," + last_label +
                   "]: " + std::to_string(answered_count) + " answered\n" + report;
  return result;
}

}  // namespace home_io_control
}  // namespace esphome
