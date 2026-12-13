# ADR 0173: A boiler's override length is a setting the hub keeps and writes before the start

<!-- doxygen-label: adr0173 -->

**Status:** Accepted, amends [ADR 0153](0153-a-towel-dryers-run-length-is-a-setting-the-hub-keeps.md) · **Recorded:** 2026-12

## Context

An Atlantic Naia boiler runs an override of a zone's target for a number of hours
([issue #281](https://github.com/laberning/home_io_control/issues/281)). The boiler takes the length (`0x011B`, in
hours) when an override starts. A length of 2 hours written during a one-hour override left its time left as it was,
and the next override started with 120 minutes. A read of `0x011B` answers its prepare open with status 5 and its data
open with the single byte `18`. The room thermostat writes 24 hours with each override it sets.

[ADR 0153](0153-a-towel-dryers-run-length-is-a-setting-the-hub-keeps.md) keeps the length of a towel dryer's boost or
drying run in the hub and writes it right after a climate preset starts the run. The boiler takes its length before
the start, and a switch or the climate card starts it, not a preset.

## Decision

- **`override_duration` is a setting the hub keeps**, like the numbers of ADR 0153: the hours the user set, saved when
  they change and restored at boot. Its row reads nothing of the boiler.
- **A row's write can start a run.** The row names the reading of the run's length (`ValueWrite::run_length`). A write
  of a value other than 0 first writes the length the user set, through that reading's write row, and the row's own
  write follows only once the device has taken it. Without a set length nothing is written first.
- **The hub keeps a length by the reading it is written to**, so a preset and a row use the same store.
- **A kept length sits on its number's step.** A value between two steps is rounded to the nearest one, because the
  length's row refuses it and every later start would go without its length.

## Consequences

- An override started from Home Assistant lasts the length set there, also after a reboot and after the room
  thermostat has written its 24 hours. An override the thermostat starts lasts its own length.
- A start from the hub costs one more write session, about 2 seconds.
- The `override_time_left` sensor shows the minutes left, as a towel dryer's `remaining_time` does.

## Considered options

- **A number that writes the length to the boiler when it changes.** Rejected: the boiler answers no read of it, and
  the room thermostat overwrites it with each of its overrides.
- **No length: an override lasts what the boiler holds.** Rejected: that is the length of the thermostat's last
  override, which the user does not see.
