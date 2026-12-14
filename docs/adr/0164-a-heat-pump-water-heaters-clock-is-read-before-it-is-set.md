# ADR 0164: A heat-pump water heater's clock is read before it is set

<!-- doxygen-label: adr0164 -->

**Status:** Accepted, amends [ADR 0144](0144-the-hub-keeps-a-register-heaters-clock-in-step-with-an-optional-time-source.md)
(its rule covers a second clock register, whose clock is set to the nearest whole minute, and the difference can be
shown) and [ADR 0162](0162-an-electric-water-heaters-clock-is-written-each-hour-and-never-read.md) (the blind write is for a clock
that cannot be read) · **Recorded:** 2026-12

## Context

A heat-pump water heater with time slots heats at the hours of its own clock. The clock of one Atlantic Calypso Split V2
had fallen back to a date in 2017, which moved its slots by about six hours without any sign in Home Assistant
([issue #308](https://github.com/laberning/home_io_control/issues/308)).

The clock is register `0x000F` (family `0x00`), the register an electric water heater takes its time in
([ADR 0162](0162-an-electric-water-heaters-clock-is-written-each-hour-and-never-read.md)). Unlike that one, an Atlantic
Calypso Connecté ([issue #198](https://github.com/laberning/home_io_control/issues/198)) and a Calypso Split V2 answer a
read of it, with the eight bytes a radiator's clock has
([ADR 0144](0144-the-hub-keeps-a-register-heaters-clock-in-step-with-an-optional-time-source.md)). One byte differs:
where a radiator gives the weekday, they answer `FF`. Nobody had written the register on such a heater when this
was decided, and nobody has read it on an Explorer V4.

## Options considered

- **Write blindly each hour, as on an electric water heater.** Rejected: this clock can be read, so a clock in step
  needs no write, and a write can be checked.
- **Only show the difference.** Rejected as the whole answer: the owner would still have to set the clock at the heater.
- **The radiators' rule on the water heater's register, with the difference as a sensor** (chosen).

## Decision

1. **A readable clock is a capability.** `DeviceFeature::HOT_WATER_READABLE_CLOCK` is on the water heater's normal
   entry, on `calypso_split` and on `explorer_v4`. `HOT_WATER_CLOCK` stays the write-only clock of ADR 0162.
2. **One rule for every readable clock.** Reading, judging, writing and reading back are the code of ADR 0144. What
   differs between kinds is data: the register, whether the weekday may be unreported, and whether the clock is set to
   a whole minute (point 7).
3. **A weekday of `FF` means "not reported", where the kind says so.** The clock is then judged by date and time alone.
   Any other weekday that does not fit the date is a wrong clock, as on a radiator. The hub always writes the real
   weekday, Monday as 0.
4. **Two keys, each with its own effect.** `clock_difference:` shows the heater's clock minus the hub's time, in
   seconds, negative when the heater is behind; it never writes. `sync_clock: true` sets the clock by the rule of ADR
   0144. With either key the clock is read once an hour, with neither it is never read. Both need `time_id:` on the hub.
5. **The two stops of ADR 0144 end the writes only.** After a write that did not hold, or after three sets in a row,
   the hub writes no more until the next restart. Where the difference is shown, reading goes on, so the owner still
   sees that the clock is off.
6. **No answer, no guess.** The sensor has no value until both times are known and the heater's is a date. A heater that
   answers the register empty is logged once and not asked again until the next restart.
7. **The clock is set to the nearest whole minute.** A Calypso Split V2 takes the minute of a write and starts it at
   second 0: written 33 seconds into a minute, its clock stood 34 seconds behind (issue #308). With the hub's own second
   such a clock ends up to 59 seconds behind, fails the ten-second read-back check of ADR 0144 and may be off again at
   the next check. The hub writes second 0 of the nearest minute, so the clock is at most about half a minute off, and
   allows the read-back that rounding on top of the ten seconds. A radiator is given
   the hub's own second.

## Consequences

- An owner sees a wrong clock before choosing to let the hub set it.
- One read an hour for a heater that asked, and a write with its read-back only when the clock is more than a minute off.
- The write is confirmed on one Calypso Split V2 (issue #308) and experimental on the other heat-pump water heaters. A
  heater that does not take it costs the writes ADR 0144 allows, and a warning.
- One reading on that Split V2 does not fit point 7: a few minutes after a write the clock stood 85 seconds behind,
  while four minutes after the next write it stood 34 seconds behind as expected. The cause is unknown. A clock that
  slips like that after every set is written at most three times in a row.
- The change between summer and winter time makes the difference jump by an hour until the next check sets the clock.
- The time slots themselves are a separate option with its own rules ([ADR 0168](0168-a-water-heaters-two-heating-slots-are-written-together-after-a-read.md)).
