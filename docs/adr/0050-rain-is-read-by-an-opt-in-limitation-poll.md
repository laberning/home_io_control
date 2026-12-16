# ADR 0050: Rain is read by an opt-in limitation poll

<!-- doxygen-label: adr0050 -->

**Status:** Accepted, amended by [ADR 0064](0064-a-sensor-reading-is-drawn-by-a-re-sent-event-subscription.md) (one retry a minute after an unanswered poll; the schedule class is `PeriodicPollPolicy`), [ADR 0125](0125-byte-0-of-a-limitation-answer-is-a-result-code-and-state.md) (byte 0 of the answer is the status byte) and [ADR 0146](0146-a-reading-poll-stops-when-the-device-answers-command-unknown.md) (a "command unknown" answer ends the poll until restart); extended in place for a rain override (see Decision) · **Recorded:** 2026-10

## Context

A VELUX window with a wired rain sensor limits its own opening while it rains. The rain sensor
talks only to the window, so a controller learns of it only by asking (KLF 200 API specification
v3.18, section 8.1). A VELUX KLF 200 asks with a limitation read (request `0x25`, reply `0x26`,
section 10.5), and Home Assistant's VELUX integration calls the result rain when the resulting
minimum limit is 89 % or more (observed 89, 91, 93 and 100 %).

ADR 0049 derives a rain flag from ordinary status replies. It sees rain only when the window had to
move or clamped a command, so a window at rest during a shower shows nothing. It rejected a timer
that polls every window; that was a default cost on every install for a state most installs do not
have.

## Options considered

- **Poll every window always.** Rejected: transmit time on a shared band for every install, whether
  or not a rain sensor is wired.
- **Poll on an opt-in per-cover interval** (chosen).
- **A Home Assistant action the user schedules.** Rejected: the schedule would live in an
  automation, outside the hub that knows which windows are busy and how much it has transmitted.
- **Extend the status poll to also read the limitation.** Rejected: the status poll's cadence is
  chosen for movement tracking, not for a reading that changes with the weather.

## Decision

- A cover that declares `rain_sensor_poll_interval` (minimum one minute, no default) is polled on
  that interval and gets a `<Cover Name> Rain sensor` binary sensor. A cover without the key is
  never polled and gets no entity.
- The poll reads the minimum limitation: one request instead of the gateway's pair (a second read follows only for
  a partial limit, below).
- `decisions::rain_from_limitation_reply()` decides: the main parameter's value at or above
  89 % is rain, anything below is dry, and a value that is not a percentage is unknown. The
  originator and remaining time of that answer are logged but are not part of the rule.
- A limit above 0 % and below 89 % has more than one cause: a remote's rain override reads 50 % for about 15 minutes
  while it still rains. Only such a limit makes the same poll send one more read, the window's entry
  (`create_limitation_entry_read()`), whose answer ends with an originator
  ([issue #272](https://github.com/laberning/home_io_control/issues/272), corpus
  `velux_window_probe_limitation_entry_remote_override_sx1262`). `decisions::rain_from_limitation_answers()` then
  decides: 89 % or more is rain as before; an entry that names the rain sensor is rain; an entry that names the user
  keeps the state the sensor had before (dry when it had none); a missing or refused entry leaves the value rule. A dry or fully limited
  window is polled with the same single request as before.
- After the hub's own rain override ([ADR 0154](0154-a-windows-rain-protection-is-lifted-only-the-way-its-remote-does-it.md))
  the window answers every read like dry weather, so the hub's memory of that override keeps the sensor on while it
  runs.
- A change of the rain state or of the limit itself between two polls makes the hub read the cover's status once. The
  limit is compared on its own, because the sensor stays on through an override: when the override ends, the window
  closes by itself and only its limit changes. When the window takes the hub's own override in rain, the hub notes the
  limit as lifted, so the end of that override is seen even when no poll ran during it. A remote's override that
  starts and ends between two polls stays unseen.
- The state is unknown until the first answer and again after three consecutive unanswered polls.
- `RainPollPolicy` owns the schedule. Every poll is scheduled with a random offset of up to 10 % of
  the interval, and the first poll after boot is spread over 30 seconds, so devices that share an
  interval do not transmit together.
- A moving device is not asked; the poll is retried 30 seconds later.
- The poll is a background operation: commands and 1W activity go first, and pairing flushes it.
- The reading is independent of ADR 0049's `limited_by_rain` flag and of the Active Issue sensor.

## Consequences

- **Transmit time is the user's choice and is not enforced.** The documentation gives the cost per
  interval; the hub does not stop a one-minute poll on a `low_power` device from using more than
  the hourly allowance.
- **Latency equals the interval.** A shower that starts just after a poll shows up at the next one.
- **A missed poll counts in the device's Exchange Failures** like any other unanswered request, and
  it never touches the status poll's backoff ladder.
- **The reply is accepted only inside an exchange the hub started** (ADR 0022). A VELUX window
  answers the read without a challenge; a Somfy awning challenges it and answers after the exchange
  engine's usual authentication. An overheard `0x26` is still only logged, and a poll never changes
  a device's position, target or movement state.
- **The override rule rests on one window.** The entry answers come from one VELUX CVP 060090 (a rain lock, a remote's
  override, the hub's override and dry weather), and the same window confirmed the rule in rain through both
  overrides (issue #272). The decision is one pure function.
- **The rule rests on one captured wet reply.** A VELUX window answers the minimum read with 93 %
  (`BA 00`) under rain and 0 % dry, with originator and remaining time `00` in both; the rule is one
  function and one constant, so a window that behaves differently changes one place. The originator
  of that 5-byte answer is therefore not a usable signal, which matches leaving it out of the rule.
- **Other manufacturers are not supported.** A Somfy Sunea awning answers the read, but its reply
  does not fit the layout the rule decodes (the first data byte is `05`, not the main parameter).
  The rule reads that as unknown, so the sensor stays without state on such a device.
