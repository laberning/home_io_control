# ADR 0162: An electric water heater's clock is written each hour and never read

<!-- doxygen-label: adr0162 -->

**Status:** Accepted, amends [ADR 0144](0144-the-hub-keeps-a-register-heaters-clock-in-step-with-an-optional-time-source.md)
(a second kind of clock, written without a read) and [ADR 0161](0161-an-electric-water-heaters-absence-can-end-by-itself-at-a-date.md)
(the clock a dated absence runs on); amended by [ADR 0164](0164-a-heat-pump-water-heaters-clock-is-read-before-it-is-set.md) (a water heater's clock that can be read is read first) · **Recorded:** 2026-12

## Context

A dated absence ([ADR 0161](0161-an-electric-water-heaters-absence-can-end-by-itself-at-a-date.md)) starts and ends on
the water heater's own clock. A Thermor Malicio (`io_model: electric_water_heater`) entered an absence about a minute
after its start on 2026-12-12 in the afternoon, so its clock was off by about that much.

The same evening its vendor bridge was unplugged and plugged in again while a hub listened. About a minute after power
came back, the bridge asked the heater for its status and name, read a few registers, and wrote
`0C 61 00 0F 0D 10 13 0C 05 0C EA 07`: register `0x000F` (family `0x00`), Saturday 2026-12-12 19:16:13. These are
the eight bytes of a heater clock, as in register `0x010F` of a radiator
([ADR 0144](0144-the-hub-keeps-a-register-heaters-clock-in-step-with-an-optional-time-source.md)), in local time,
about two seconds behind the hub's time. After that write, an absence programmed from the hub for 19:45:00 to
19:55:00 started between one and eight seconds after its start, by the hub's reads of the target, and ended between
five and eleven seconds after its end.

Read with the hub's register probe, `0x000F` answers with no value bytes, and so does `0x010F`, the clock of a radiator.
No register from `0x00` to `0x9F` holds a date and time. The clock can be written; it cannot be read. How often the
bridge writes it other than when it starts is not known.

## Decision

1. **The water heater's clock is a capability of its own.** `DeviceFeature::HOT_WATER_CLOCK`, on the
   `electric_water_heater` row, says the kind holds a write-only clock in register `0x000F`. It is not
   `HEATER_CLOCK`, whose rule reads before it writes.
2. **Opt-in as for a radiator.** `sync_clock: true` on the water heater entry marks the heater
   (`HeaterController::enable_clock_sync()`); it needs `time_id:` on the hub, as on a climate entry
   (`final_validation.py`), and a kind with `HOT_WATER_CLOCK`.
3. **The same step, without the read.** `check_heater_clock()` runs as the last step of the water heater's poll, after
   the dates of a dated absence. For a heater with `HOT_WATER_CLOCK` it reads nothing: when due, it writes the hub's
   local time to `0x000F`, and the heater's acknowledgement is the only confirmation. It is due at the first poll
   that answered while the hub has a valid time, which follows the hub's start, then an hour after each acknowledged
   write: the interval of ADR 0144, which also brings in the change between summer and winter time within the hour.
4. **A missed write is sent again, then hourly.** A write the heater does not acknowledge stays due, so the next poll
   sends it again. After three misses in a row the next try waits an hour, so a heater that never takes the write is
   written to no more often than one that does. ADR 0144 stops a radiator's writes for the boot after a write that did
   not hold, because its read-back can prove the write wrong; here nothing can, so the hub keeps trying. An
   acknowledgement for another register counts as a miss, and so does one that carries a time more than ten seconds (ADR
   0144's tolerance for a read-back) from the one sent: the heater kept its own. A Thermor Malicio's acknowledgement
   repeats the time sent (corpus `thermor_malicio_exchange_dated_absence_answers`). One that carries no value counts as
   taken, because the register reads back empty too. The writes never fail the poll.
5. **Logging.** The first acknowledged write of a boot is logged at INFO with the time written, the later ones at DEBUG.
   The first miss is a warning; the misses that follow it directly are logged at DEBUG, next to the line every failed
   exchange logs.

## Consequences

- An installation with the hub alone keeps the heater's clock right, so a dated absence starts and ends on time
  without the vendor's bridge.
- With the bridge still running, both write the same register from their own times; both are local time, so the clock
  stays within a few seconds either way.
- One write an hour per heater that asked, and up to two more after a miss. Nothing shows the heater's clock in Home
  Assistant, because nothing can read it.
- A heater that keeps another time and acknowledges the write without a value would go unnoticed; only the timing of a
  dated absence would show it.
