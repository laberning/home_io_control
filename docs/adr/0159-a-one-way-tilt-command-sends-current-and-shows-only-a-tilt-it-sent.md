# ADR 0159: A one-way tilt command sends Current as its main parameter and shows only a tilt it sent

<!-- doxygen-label: adr0159 -->

**Status:** Accepted, amended by [ADR 0160](0160-a-one-way-position-carries-the-tilt-only-when-asked.md) (a call that names a position and a tilt sends one frame with both; replaces decision 4) · **Recorded:** 2026-12

## Context

A two-way blind takes a tilt in a functional parameter next to a main parameter that says "ignore"
(`0xD400`), and reports the slat angle back. A one-way
blind has no reply: the hub sends and never learns where the slats are. The captures of two real remotes
show how a one-way tilt looks on the air. The wheel of a Somfy Situo 5 Variation io sends an `EXECUTE`
frame whose main parameter is "current position" and whose third functional parameter carries the slat
orientation (corpus `somfy_situo_5_variation_oneway_venetian_blind_wheel_sx1262`), and a second capture shows
another remote doing the same with a step of 8 points (corpus `tilt_cover_statuspoll_linked_remote_triggers`,
issue #23). A "current
position" main parameter moves no position, and a running blind stops on it, which is what a remote that
turns slats does. Pull request #306 proposed sending a tilt in the same shape, and its author reports from his
bench that such a frame from his hub turns the slats of his exterior venetian blinds and stops a running move. No
capture of the hub's own tilt frame exists yet.

Which functional parameter holds the slats depends on the kind. On an exterior venetian blind the third is
the slat orientation; on an interior venetian blind the same parameter is the travel speed (KLF 200 API specification v3.18, tables 275 and
276), so a tilt frame sent there would set a speed.

The cover has to show something. It never hears the blind, and it cannot know an angle nobody told it.

## Decision

1. **A one-way tilt command is the command Current plus one functional parameter.** The main parameter is
   "current position" (`0xD200`), the third functional parameter is the absolute orientation, and the frame
   is signed and sequenced like every one-way frame. The two-way tilt keeps its own main parameter
   (`0xD400`). The one-way frame builders take one optional functional parameter, a number and a value, in
   place of the fixed first parameter; a frame without it is byte-identical to the frames of before.
2. **The capability `ONEWAY_TILT` offers it**, on the exterior venetian blind row only (ADR 0098). Every
   "can this identity tilt" question goes through one function that reads the capability, never a device
   type number. The cover's reading of a wheel step as a tilt is gated by the same function, so on another
   kind the third parameter is not read as a tilt and the frame stays the stop its main parameter says.
   `execute_fp1:` is rejected at validation on a kind that tilts.
3. **The cover shows a tilt only after an absolute tilt was sent or heard.** A tilt the hub sent counts
   when the report says its frame reached the radio, a tilt of a followed remote when the hub heard it.
   Before that, wheel steps change nothing shown; afterwards a step adds its points and the result stays
   between 0 and 100. Nothing is optimistic in the cover's control call: the state follows the report. The
   tilt is an assumed state and is not stored (ADR 0018). The absolute value uses the scale and polarity of the
   two-way tilt (100 is open), through one encoder that the two-way and one-way builders share.
4. **A tilt goes out on its own.** A call with a position and a tilt handles the position and drops the
   tilt with one log line; a frame that carries both is a separate decision. *Replaced by
   [ADR 0160](0160-a-one-way-position-carries-the-tilt-only-when-asked.md): a call that names both sends one frame
   with both.*
5. **A hub action `oneway_set_tilt` reaches the same command** (ADR 0138), through the operation queue like
   every command (ADR 0143).

## Consequences

- The polarity of the absolute value and the direction of a step are taken from the two-way scale and the
  labels of the captured wheel turns. The author of pull request #306 confirmed both on three exterior
  venetian blinds: 100 opens the slats, and one wheel click toward more light reads +7.
- An identity that enrolled on several devices stops all of them on a tilt frame, as on any frame whose
  main parameter is "current position"; with `execute_broadcast: all` that includes devices of other types.
- ESPHome has no "unknown" tilt, so until a tilt is known Home Assistant shows the cover's starting tilt, open; the
  documentation tells the user to read it as not known yet.
- A new kind that tilts is one capability on its row; the cover, the action and the build check follow.
- The builders carry at most one functional parameter; a frame with several needs the form extended.

## Considered options

- **A separate frame builder for tilt.** Rejected: it would duplicate the frame layout, its signing and
  its checks for one differing field.
- **Show the commanded tilt at once.** Rejected: a command the radio never sent would be shown as done.
- **Offer tilt on every venetian blind.** Rejected: on the interior kind the parameter is the travel speed.
