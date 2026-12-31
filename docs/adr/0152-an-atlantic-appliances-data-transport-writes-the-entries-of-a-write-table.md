# ADR 0152: An Atlantic appliance's data transport writes the entries of a write table

<!-- doxygen-label: adr0152 -->

**Status:** Accepted, amends [ADR 0062](0062-a-read-only-data-transport-probe.md), [ADR 0099](0099-scheduled-transfer-reads-use-one-session-and-a-queued-reader.md) and [ADR 0110](0110-a-device-values-row-says-how-it-is-written-too.md); amended by [ADR 0178](0178-a-command-to-a-unit-with-busy-thermostats-waits-in-the-queue-and-is-tried-again.md) · **Recorded:** 2026-12

## Context

An Atlantic boiler (node type `0x16`, subtype 2) keeps its settings as entries of a data object, the same object
the hub already reads through the data transport (ADR 0099). A reporter wrote the heating mode of a zone from the
hub's own node id and read it back, with the frames, and reports writing and reading back the zone's comfort and eco
targets and the hot-water comfort and eco targets ([issue #281](https://github.com/laberning/home_io_control/issues/281)).
No read of the mode or of the two hot-water settings by the hub has been captured; their read form rests on the
reporter's stated bytes, so those readings stay experimental. A write is one session: an open with
command `0x48` naming class `0x0C`, object `0x1001`, the entry's offset and the length of the value, answered by
`0x49`; one block `0x4A` that carries the value, answered by `0x4B`; and a close `0x4A` without data. The boiler
asks no authentication and accepts a write from an id it has never been introduced to. It ignores a value outside
its own limits without an error, and it refuses a write open of an entry it computes itself (status 4).

ADR 0062 point 3 and ADR 0099 point 4 make the transport read-only by construction: no builder for `0x48` and no
`0x4A` with data. ADR 0110 encodes a written value with the form of the row's read side; the boiler answers a read
with a marker byte before the value and takes a write without it, so the two forms differ.

## Decision

1. **A write table, separate from the read recipes.** `TRANSFER_WRITE_ENTRIES` lists every entry the hub may write:
   class, object, offset, the length of the value and its form (codec and range). The write open, the data block and
   the close are built only for an entry of that table, with exactly its length and a value its form accepts; any
   other offset, length or value builds nothing. The read recipes stay read-only, and nothing in the reader builds a
   write.
2. **A write is a write side of a reading row** (ADR 0110), with the target `TransferEntryWrite{entry}`. Its value is
   encoded by the entry's form, not by the read side's: this amends ADR 0110 point 1 for this target only. The range
   of the entry is the range the Home Assistant number offers and the range `plan_value_write()` checks; a value
   outside it is refused, never clamped. An entry's range is a product fact of the device kind's row, so another
   model brings its own row. Units that keep a setting at the same entry in the same form share the row: the comfort and
   eco targets of the boiler and the heat pump. An entry of a further zone is a row of its own. A
   setting that has not been written on every unit or zone it is offered for is read before it is written
   ([ADR 0168](0168-a-water-heaters-two-heating-slots-are-written-together-after-a-read.md)): a write before the first
   valid value is refused and has the entry read at once. A named setting (the heating mode) writes only the values its
   row names for writing, inside the entry's range: a zone's mode that has no such name shows as the read-only option
   `other`, the hub logs the value, and choosing `other` writes nothing.
3. **Who is written to.** Only a device declared in YAML, from the hub's own node id, with the originator byte of the
   captured write. Holding the device's key is not a condition: the boiler does not check it, and the declaration is
   the guard, the same rule as for every other device kind.
   An Atlantic heat pump (subtype 1) does judge the sender: it took a write of a zone's comfort target from the id of
   the room thermostat paired with it and refused the same write from an id it did not know with `BAD_MAC`
   ([issue #244](https://github.com/laberning/home_io_control/issues/244)). The hub still writes under its own
   `node_id:` only. After a key extraction that is the id of the vendor hub, a controller the heat pump knows.
   One heat pump took the comfort and eco targets of both zones from a hub that was set up by key extraction.
   The hub never takes over the id of another controller that it overheard, and it names the refusal and its likely
   cause in the log.
4. **How a write runs.** It is a queued heater write step (ADR 0141, ADR 0143) that `HeaterController::write_value()`
   runs as one session through the hub's exchange: open, block, close, with the 650 ms between requests that every
   transfer keeps. Once the boiler accepted the open, the last request is the close.
5. **A write gives way like a read** (ADR 0099 point 5). It is not sent while a data-transport frame of another
   controller to or from that device was heard in the last 15 s, or while the hub's own read of that device is open;
   the step reports not sent with one log line, and the entity keeps the state the device last confirmed.
6. **After an accepted write the hub reads the entry back** through the queued reader, the read side of the row and
   then the readings the write names as changed (ADR 0142). The entity shows what the read answered, never the value
   sent. A boiler answers the first read of an entry after a write with one byte instead of its value, so its rows of
   the write table read the entry again after that byte.
7. **A data-object reading may carry a valid range, and the value the device answers when it has none.** A boiler
   reports a heating target of 0.0 °C while its heating is stopped. The row names that answer, which decodes as NaN
   like a sensor fault, so the reading shows no value at once and the read counts as answered. Any other value outside
   the range is a miss.

## Consequences

- Writing a further entry is one row of the write table and one write side; no new builder.
- A write takes about two seconds of radio time and holds the radio for it, like a register heater's write sequence.
- A write tried during another controller's session is refused, not delayed; the user tries again.
- The read recipes and the `read_object` probe are unchanged.

## Considered options

- **One table for reads and writes.** Rejected: the read allowlist would then also name what may be written, and an
  offset added for a read would become writable.
- **Writing with the read side's form.** Rejected: the boiler answers reads with a marker byte that a write does not
  carry.
- **Holding a refused write until the other controller is quiet.** Rejected for now: a queued write that runs many
  seconds after the user's change surprises more than a refusal, and the reader already holds work for that device.
