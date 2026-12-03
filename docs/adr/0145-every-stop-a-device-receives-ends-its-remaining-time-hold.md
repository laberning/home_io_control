# ADR 0145: Every STOP a device receives ends its remaining-time hold and makes the next poll a settle read

<!-- doxygen-label: adr0145 -->

**Status:** Accepted · **Recorded:** 2026-12

Amends [ADR 0040](0040-low-power-start-preamble-follows-the-wake-belief.md) (what a STOP heard from a
remote does to the wake belief) and [ADR 0077](0077-a-moving-cover-stays-awake-believed-until-its-remaining-time-runs-out.md)
(what ends the remaining-time hold).

## Context

A low-power receiver that is travelling hears the short start preamble; at rest it hears only the
wake-up preamble (ADR 0040). While a moving cover's reported remaining time has not run out, a
silent exchange does not spend its moving evidence, so the next poll leads short again (ADR 0077).

A STOP voids that count: the device was told to stop, so it can be at rest long before the count
runs out. The hub treated the three ways a STOP reaches a device differently:

- its own accepted STOP kept the moving evidence and made the next poll a settle read (ADR 0040,
  amendment), but left the count in place;
- a linked one-way remote's STOP cleared the moving evidence entirely;
- another two-way controller's STOP changed nothing, so the hub kept polling with the short preamble
  until the count ran out.

On 2.4 GHz a VELUX skylight blind stopped by its two-way remote rested at 30 %, ignored four short
status reads over about 11 s and answered the first wake-up read at once; the cover showed "closing"
for about 16 s after the press (corpus captures `velux_klr200_exchange_stop_while_moving_2g4` and
`velux_skylight_blind_statuspoll_rewake_after_remote_stop_2g4`).

## Decision

- **One rule for every STOP a device receives:** the hub's own accepted STOP, another two-way
  controller's EXECUTE with main parameter STOP (to a registered device, or from a linked two-way
  controller to its devices), and a linked one-way remote's STOP.
- **The remaining-time hold ends.** The device's recorded end of travel is forgotten; its moving
  evidence stays as it was. A silent exchange after the STOP therefore spends the evidence again
  (ADR 0040), and the next exchange leads with the wake-up preamble.
- **The next status poll is the post-STOP settle read** (ADR 0040, ADR 0074): a device believed
  moving gets short, wake-up, wake-up; a device believed at rest gets the wake-up preamble on every
  try.
- The moving evidence is kept rather than cleared because a VELUX SSL acknowledged a mid-travel STOP
  with "moving" and ignored the wake-up preamble while winding down (ADR 0040, amendment). The
  one-way STOP follows the same rule and no longer clears the evidence.

## Consequences

- A remote STOP is shown within the first poll after it, about 4 to 5 s after the press on the
  captured blind, instead of when the reported count runs out. Not yet re-measured on hardware.
- The first poll after a heard STOP has up to three tries instead of one; a device that is not
  low-power keeps its preamble.
- After a one-way remote's STOP the next poll to a low-power device believed moving makes one short
  try before the wake-up tries, where it led with the wake-up before.
- A STOP the hub does not hear changes nothing, as before. An overheard reply of the device to
  another controller is still not applied.

## Considered options

- **Lead with the wake-up after the first short miss.** Undoes ADR 0077: a moving cover that misses
  one frame would be sent the wake-up preamble it ignores.
- **Apply the device's overheard "stopped" reply to the other controller.** Changes the rule that
  only the hub's own reads set a device's state, for every device kind; a separate decision.
- **Clear the moving evidence on every STOP, as the one-way path did.** One short try faster, but
  wrong for a motor that is still winding down.
