# ADR 0146: A reading poll stops when the device answers "command unknown"

<!-- doxygen-label: adr0146 -->

**Status:** Accepted, amends [ADR 0064](0064-a-sensor-reading-is-drawn-by-a-re-sent-event-subscription.md) (point 6) and [ADR 0050](0050-rain-is-read-by-an-opt-in-limitation-poll.md) (its miss rule) · **Recorded:** 2026-12

## Context

A scheduled reading (sun level, battery level, rain) is asked for on every interval
([ADR 0064](0064-a-sensor-reading-is-drawn-by-a-re-sent-event-subscription.md),
[ADR 0107](0107-a-covers-periodic-readings-and-battery-state-are-reading-rows-on-one-schedule.md)).
An error reply counts as a miss, the log names it once, and the next interval asks again.

Two VELUX receivers answer the sun level request with `ERROR_RESP FE 08`, result code 1, "command
unknown": a DSL solar blackout blind
([issue #57](https://github.com/laberning/home_io_control/issues/57)), which refuses before the
security check, and a roof window
([issue #242](https://github.com/laberning/home_io_control/issues/242)), which answers the battery
level request the same way. The code says the device does not offer the command, so the next
interval gets the same answer. Each ask costs transmit time, and a `low_power` device is woken with
the long preamble for it. Until now the only remedy was to remove the poll interval from the YAML.

## Options considered

- **Keep asking** and leave it to the user to remove the key. Rejected: the hub already knows the
  answer, and a battery motor pays for every repeat.
- **Stop after any error reply.** Rejected: other codes can describe a passing state (a busy or
  locked device), and no capture shows that they stay.
- **Remember the refusal across restarts.** Rejected: a stored flag would outlive a firmware
  change of the device or a corrected YAML, and one refused request per boot is cheap.
- **Stop for this boot after "command unknown"** (chosen).

## Decision

1. A scheduled reading that one frame answers (an event subscription, a limitation read) is taken
   off its schedule when the device answers the request with `CMD_ERROR_RESP` and result byte
   `RESULT_COMMAND_UNKNOWN`. The hub does not ask for that reading of that device again until it
   restarts. No retry follows.
2. Only that reading stops. The device's other readings, its status polls and the same reading of
   other devices keep their schedules.
3. The reading loses its value, so its sensor shows no state.
4. One warning names the device, the reading, the answer and the YAML key to remove.
5. Every other error reply keeps the rule of ADR 0064 point 6: it counts as a miss at once and the
   poll goes on.

The rule is `decisions::reading_refusal_ends_poll()`; `PeriodicPollPolicy::stop()` removes the
schedule entry.

## Consequences

- A refusing device costs one request per reading and boot instead of one per interval.
- A device that would answer "command unknown" only in a passing state stays unread until the next
  restart. No capture shows such a device.
- The sensor entity of a refused reading stays in Home Assistant without a state until the key is
  removed.
- Whether a device refuses can still only be learned by asking once.
