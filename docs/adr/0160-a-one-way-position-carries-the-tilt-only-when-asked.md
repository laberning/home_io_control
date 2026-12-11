# ADR 0160: A one-way position carries the tilt only when asked

<!-- doxygen-label: adr0160 -->

**Status:** Accepted, amends [ADR 0159](0159-a-one-way-tilt-command-sends-current-and-shows-only-a-tilt-it-sent.md) (replaces its decision 4) · **Recorded:** 2026-12

## Context

A one-way venetian blind turns its slats while it travels, and a tilt frame (main parameter "current", ADR 0159)
stops a running move. The author of pull request #306 describes from his bench what that does to a cover with a
position slider and a tilt slider side by side in Home Assistant, with no feedback from the blind: a position and
then a tilt stops the travel where it is, and a tilt and then a position loses the tilt, because the travel turns
the slats. He also reports that one frame with the position as its main parameter and the tilt in functional
parameter 3 makes his blinds travel to the position first and then set the slats. The public VELUX KLF 200 API
specification v3.18 (Appendix 1, table 275) lists the access methods the two parameters use, and the captured
remote sends its slat steps in functional parameter 3 (ADR 0159).

Whether the hub should send the tilt it last knew with every new position is a different question. The hub cannot
read the slat angle back, so a tilt sent along is a value it never confirmed. ADR 0159 decided that a tilt goes out
on its own, and a call with both drops the tilt.

## Decision

1. **A position and a tilt can travel in one frame.** The frame is the position frame (main parameter = the
   position, mirrored for an inverted identity) with the tilt in functional parameter 3 (not mirrored: it is an angle).
   No new builder and no new operation kind exist: the queued position carries an optional tilt, and the report
   names it (`position 40% TILT 60%`, `OPEN TILT 60%`, `CLOSE TILT 60%`).
2. **A call that names both sends the combined frame.** The action `oneway_set_position_and_tilt` and a cover call
   with a position and a tilt do, at any position, the ends included. The cover does it on `set_position: frame`;
   a timed run sends open, close and a stop, which carry no tilt, so there the position is handled and the tilt
   dropped with one log line.
3. **A position alone carries no tilt, unless the cover is told to.** The option `tilt_with_position` (default off)
   adds the last absolute tilt the cover knows (sent or followed, ADR 0159) to a position strictly between the
   ends. Open, close and a position at an end stay the plain frame, the one the captured remote sends for its up and
   down buttons; Home Assistant's open and close reach the cover as a position at an end, so the two cannot be told
   apart. With no known tilt nothing is added. The option needs `set_position: frame` and a kind with the capability
   `ONEWAY_TILT`; configuration validation rejects it otherwise.
4. **One rule decides.** A pure function of the position, the call's own tilt, the option and the known tilt
   answers whether a tilt goes out; the cover and the slider pass values and send the answer.
5. **A timed run never carries a tilt.**

## Consequences

- With the option off, a run turns the slats and the tilt the cover shows goes stale until the next tilt is sent
  or heard; the documentation says so. With it on, the hub repeats a value it never confirmed, which is why the
  option is opt-in.
- Home Assistant shows 100 until a tilt is known (ADR 0159); the option sends nothing before then.
- The order of travel and slats rests on one bench report of the pull request's author and on no capture of the
  hub's own frame. The feature stays experimental until a blind confirms it, also at positions other than 50 %.
- An action `oneway_set_position_and_tilt` reaches the same command for automations that set both at once.
- A position of exactly 50 % shares its wire value with the force-open alias, and the cover does not read that value
  as a position. A combined frame at 50 % changes the tilt the cover shows, but its position estimate stays where it
  was, as for a plain position frame at 50 %.

## Considered options

- **Always send the known tilt with a position.** Rejected as the default: the hub never confirmed the value, and a
  remote it did not hear or a run may have turned the slats since. It is the opt-in `tilt_with_position`.
- **Also send the known tilt with open and close under the option.** Rejected: open and close would no longer be the
  frames a remote sends for them, and a call that names both already reaches the ends with a tilt.
- **Treat the tilt Home Assistant shows as known.** Rejected: before a tilt is sent or heard it shows 100 only
  because ESPHome has no unknown tilt (ADR 0159).
- **Send the position and then a separate tilt frame.** Rejected: the tilt frame stops the travel (ADR 0159).
