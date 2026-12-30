# ADR 0177: One read of a table fills a reading of every zone

<!-- doxygen-label: adr0177 -->

**Status:** Accepted, amends [ADR 0099](0099-scheduled-transfer-reads-use-one-session-and-a-queued-reader.md) and [ADR 0108](0108-a-scheduled-read-is-in-flight-once-and-waits-only-for-its-own-device.md) · **Recorded:** 2026-12

## Context

A unit with zones keeps a value of all its zones in one table beside the single entries: on an Atlantic heat pump the
table at `0x0189` began `80 00 BE 00 D5`, the room temperatures of two zones
([issue #244](https://github.com/laberning/home_io_control/issues/244)), and a ducted air conditioner answers with 33
bytes for its rooms ([issue #339](https://github.com/laberning/home_io_control/issues/339)). The unit serves one transfer
at a time and its thermostats use the same transport. With five rooms, single reads open five sessions for each value.

[ADR 0108](0108-a-scheduled-read-is-in-flight-once-and-waits-only-for-its-own-device.md) left sharing a read open until a
device needs it. The same unit answers a block request sooner than the 650 ms that every recipe waits.

## Decision

1. **A data-object source may name a table** beside its single entry: the offset of the table, the first byte of zone 1
   and the distance to the next zone. Codec, range and no-value answer are those of the row for both. Where the table
   has one value marker ahead of all zones, as both reported tables do, a zone's value is that marker and the zone's
   own bytes, the shape of a single entry.
2. **A due zone takes the others along.** When one zone of a reading with a table is due, every scheduled zone of that
   reading counts as due with it, and one read of the table serves them all. The read is a retry after silence for all
   of them or for none, as it is for the due zone.
3. **Each zone is judged on its own.** A zone whose bytes are missing or hold no usable value counts a miss of its own.
   An ending of the whole read applies to every zone it was made for, by the rules of
   [ADR 0102](0102-a-device-without-a-main-entity-is-declared-by-a-sensor-entry-and-its-data-object-readings-run-on-a-schedule.md).
   A zone found absent while another read of it is running stays absent, whatever that read brings.
4. **A read-back reads the single entry** of the zone that was written.
5. **The pause before a block request and the close is a field of the recipe,** like the pause before an open. The
   default stays 650 ms.

## Consequences

- A row without a table is read as before. The heat pump and the boiler keep their single reads, so their frames do not
  change.
- The offset of a table has to be listed in the recipe, and the bytes of every zone must lie within the recipe's limit.
- No row uses a table until a unit with more zones is added; the behaviour is tested with a table of the tests.

## Considered options

- **Join equal reads in the transfer reader.** Rejected: the reader does not know what a reading is (ADR 0108), and single
  entries have different offsets.
- **One schedule entry for the whole table.** Rejected: miss counts and absent marks belong to a zone.
- **Read the table after a write too.** Rejected: it carries more bytes, and the single entry is what was written.
