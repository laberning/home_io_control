# ADR 0094: A towel dryer target in a comfort period changes the comfort temperature

<!-- doxygen-label: adr0094 -->

**Status:** Accepted, amends [ADR 0092](0092-a-target-set-in-auto-is-a-temporary-override.md) for the towel dryer and, as amended in 2026-12, for the radiator family · **Recorded:** 2026-11

## Context

[ADR 0092](0092-a-target-set-in-auto-is-a-temporary-override.md) makes a target set while a heater's
programme runs (`auto` on the card) a temporary override, written to register `0x011D` and read back, in
every period. Its Consequences name the case this record answers: if a heater refuses the override in a
comfort period, the rule for that heater kind returns to what its panel does.

On an Atlantic Adelis towel dryer in PROG
([issue #202](https://github.com/laberning/home_io_control/issues/202)):

- in an eco period the override is taken: the display shows it, it holds across polls and ends at the
  next comfort period, and writing 0 ends it early;
- in a comfort period the write is acknowledged, the register reads 0 right after and the dryer keeps its
  temperature. A target set then does nothing.

The dryer's own panel does the same split: in an eco period a change is temporary until the next comfort
period, in a comfort period it changes the comfort temperature.

The towel dryer answers the status read with its heating level, comfort or eco
([ADR 0091](0091-every-climate-preset-is-a-command-and-the-heating-level-is-a-sensor.md)). The value a
poll stored can be one or two polls old.

The radiator family (AGILIA IO, Sauter Hekla, Thermor EMOTION 3 H) shares one profile and has no known
answer to the status read with a level. A Thermor EMOTION 3 H in PROG takes the override in an eco period
(the display shows it, `0x011D` reads 15.0) and refuses it in a comfort period and in AUTO
([issue #228](https://github.com/laberning/home_io_control/issues/228)); a Sauter Hekla refuses it in AUTO
([issue #222](https://github.com/laberning/home_io_control/issues/222)). Their registers show the period: in
a comfort period and in AUTO the temperature in force (`0x012A`) equals the comfort setpoint (`0x0103`)
(16.0 and 16.0, 7.0 and 7.0 on the EMOTION 3 H, 21.0 and 21.0 on the Hekla); in an eco period of PROG it is
lower (13.0 against 16.0 on the EMOTION 3 H, 19.0 against 21.0 on the Hekla); a running override reads
non-zero on `0x011D` and 0 otherwise.

## Decision

- **On a towel dryer or a radiator whose programme runs, a target in a comfort period is written to the
  comfort setpoint** (`0x0103`), as in `heat`. In an eco period it stays the override of ADR 0092, with its
  read-back.
- **The period comes from reads made for the request**, in the same step that reads the mode and the timed
  run before a target (ADR 0092). Stored values are not used. Where the period comes from is a property of
  the profile (`period_source`):
  - the towel dryer: the heating level of a status read;
  - the radiator family: three register reads, the override (`0x011D`), the temperature in force (`0x012A`)
    and the comfort setpoint (`0x0103`). A non-zero override means eco, as the radiator holds one in an eco
    period only. Otherwise a temperature in force equal to the comfort setpoint means comfort, one below it
    means eco, and one above it is no period. The values compare in the registers' own tenths of a degree.
    AUTO reads as a comfort period, which is what both radiators showed there.
- **No period, no write.** If a read gets no reply, a status level is neither comfort nor eco (a boost that
  has just ended can still show as boost), or the registers fit neither period, nothing is written and a
  warning names the device, as for a heater that does not say what it runs.
- **The split is a property of the heater kind's profile**, not a branch on the device type: an override
  taken in an eco period only needs a period source, checked at build time. The radiator profile is shared
  by three models, so the rule applies to all of them. It is confirmed on the EMOTION 3 H, the Hekla took
  the override in an eco period of PROG (issue #222), and it is experimental on the AGILIA IO.
- **After a refused override the card shows the heater's own target at once**, not only at the next poll.

## Consequences

- A target set in `auto` always has an effect on the towel dryer: in a comfort period it changes the
  comfort temperature (and the eco temperature with it, minus the setback), in an eco period it holds
  until the next comfort period.
- The same gesture has a lasting effect in one period and a temporary one in the other, as on the dryer's
  panel. The docs say so.
- A target on the towel dryer in `auto` costs one more read before its write, on a radiator three more.
- On a radiator the same split holds: a target in `auto` changes the comfort temperature in a comfort period
  and in AUTO, and holds until the next change of the programme in an eco period of PROG.
- A radiator whose registers fit neither period (a temperature in force above the comfort setpoint) gets no
  write until the next target finds them consistent.
- The three register reads pass the repeated-answer rule of
  [ADR 0104](0104-a-heaters-poll-reads-what-its-reading-rows-select.md): in a
  comfort period the temperature in force and the comfort setpoint carry the same bytes, which a control read
  settles before the period is worked out.

## Considered options

- **Keep the override in every period.** Rejected: in a comfort period a target does nothing.
- **Decide the period from the temperature in force against the comfort setpoint.** Rejected for the towel
  dryer: it needs two registers and gives the wrong answer while an override runs, and the dryer has a level
  to use instead. Used for the radiator, which has none, together with the override register: a running
  override says eco before the two temperatures are compared, which removes the wrong answer, and the values
  of issues #228 and #222 separate the periods.
- **Ask the radiator for a level.** Rejected for now: no radiator has answered a status read with one.
- **Try the override on a radiator and fall back to the comfort setpoint when it reads back 0.** Rejected as
  in ADR 0092.
- **Fall back to the comfort setpoint after a refused override.** Rejected as in ADR 0092: it would change
  the programme without saying so whenever an override fails for another reason.
