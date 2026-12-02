# ADR 0118: The wake-up preamble defaults to 510 ms

<!-- doxygen-label: adr0118 -->

**Status:** Accepted, amends [ADR 0097](0097-every-preamble-is-set-as-a-duration-the-same-on-every-radio.md) and [ADR 0115](0115-a-low-power-one-way-wake-up-lasts-the-hubs-wake-up-duration.md) · **Recorded:** 2026-11

## Context

`low_power_wake_ms` is the hub's one setting for waking a resting device: the wake-up preamble of a two-way start
frame to a `low_power:` device believed at rest (ADR 0097, default 600 ms) and, since ADR 0115, the wake-up copy of a
`low_power: true` one-way identity.

A first bench run on a Somfy Izymo dimmer (mains powered) with an enrolled one-way identity sent one command of each
burst shape, three times each. Four short copies and four 213 ms copies were obeyed every time. The `low_power: true`
shape (one wake-up copy, then three 10 ms copies) was obeyed with a wake-up of 300, 450 and 515 ms, and ignored every
time with 560 and 600 ms. So the 600 ms default made every `low_power: true` one-way command fail on that receiver.

A second run on the same dimmer measured where the limit lies. It sent `low_power: true` commands from an SX1262
board, alternating on and off, each checked by a two-way read of the dimmer's state, with the wake-up changed between
series and its length measured on the air with an SDR (the setting plus 0.1 ms at every value):

| Wake-up (ms) | Obeyed / sent |
|---|---|
| 500 | 20 / 20 |
| 505 | 119 / 119 |
| 510 | 118 / 119 |
| 515 | 39 / 39 |
| 520 | 11 / 30 |
| 525 | 2 / 20 |
| 530 to 600, in steps of 10 | 0 / 10 each |

The receiver's limit is a sharp edge between 515 and 520 ms. The first default of this record, 515 ms, sits on the
last value below it.

The two-way evidence behind the wake-up length is resting battery devices that needed a 2048-byte wake-up on an
SX1262 board, about 427 ms (ADR 0095), where a resting VELUX SSL shutter answered 12 of 16 tries. ADR 0097 set 600 ms
because a VELUX KLI 110 remote sends about that much wake-up and all eight commands to two resting SSL shutters landed
on the first try with it; it left a shorter default such as 500 ms open until tested.

## Decision

- **`low_power_wake_ms` defaults to 510 ms**, for two-way and one-way alike: two steps of the setting below the
  shortest wake-up the Izymo mostly ignored, so the default does not sit on the receiver's edge. The range (300 to 1000 ms)
  is unchanged; the setting's step is 5 ms so that the default is a value of the number entity.
- **The hub warns from 520 ms**, the shortest wake-up the second run showed mostly ignored, for a one-way identity with
  `low_power: true` that transmits with the Somfy wire profile.

## Consequences

- A `low_power: true` one-way identity is obeyed by the Izymo with the default; the default stays above the 427 ms the
  two-way battery devices needed.
- A two-way exchange with a resting `low_power:` device starts about 90 ms sooner than with 600 ms: three silent
  attempts take about 3.2 s instead of 3.5 s, up to about 4.6 s when the device challenges every attempt, and one
  wake-up uses about 14 % of the hour the EU duty cycle allows on the request channel. A `low_power: true` one-way
  command holds the radio for about 0.72 s.
- A resting SSL is untested at 510 ms; the first-try rate seen at 600 ms is not shown for it. A user whose resting
  device needs a second press sets `600`, which a Somfy one-way receiver on the same hub then ignores.
- The hub warns, once in its configuration summary at boot and once after a run-time change of the setting, when
  `low_power_wake_ms` is 520 ms or more (the shortest wake-up the second bench run showed mostly ignored) and a
  one-way identity with `low_power: true` transmits with the Somfy wire profile, an unset manufacturer included.
  Nothing is rejected or shortened, the range stays 300 to 1000 ms, and two-way devices are not warned: none has been
  measured against a long wake-up.
- A user who set `low_power_wake_ms` keeps their value. A one-way receiver that needs a longer wake-up than the Izymo
  tolerates would need a hub of its own with a longer setting; none is known.

## Considered options

- **A separate one-way wake-up setting.** Rejected: one value serves both, and the bench gives no reason to split them.
- **Keep 515 ms**, the first default of this record. Rejected: it was obeyed in every measured command, but the next
  step of the setting is already ignored most of the time, and 5 ms less costs a resting device nothing that was
  measured.
- **Keep 600 ms.** Rejected: it makes every `low_power: true` one-way command fail on the Izymo.
