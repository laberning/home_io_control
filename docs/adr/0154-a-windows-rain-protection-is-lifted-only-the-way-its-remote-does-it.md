# ADR 0154: A window's rain protection is lifted only the way its remote does it

<!-- doxygen-label: adr0154 -->

**Status:** Accepted, amended by [ADR 0165](0165-a-window-opens-in-rain-by-its-own-answer.md) (the action starts with a normal open; `force_open_device` refuses a window with a rain sensor) · **Recorded:** 2026-12

## Context

A VELUX roof window with a rain sensor refuses to open while it rains. The hub's `force_open_device` action, an
open at the highest priority level, does not change that: six authenticated tries in rain were each answered with
result code 9 and the window stayed closed
([issue #272](https://github.com/laberning/home_io_control/issues/272)).

The window's own KLR 200 remote can still open it. After the user confirms a rain warning, the remote sends two
commands 50 ms apart, captured twice by the reporter (corpus `velux_klr200_exchange_rain_override_execute_pair`):

- data `01 63 D4 00 00 80 03 84`: originator user, priority level 3, main parameter `D4 00` (ignore), no
  functional parameter 1 to 8, functional parameter 9 with the value 900;
- data `01 63 64 00 00 00`: a move to 50 %.

The window then opened to 50 %, and its minimum limit read 50 % for about 900 seconds before the rain limit came
back. The field layout is the one the public VELUX KLF 200 API gives for a command (main parameter, then the
bitmaps and values of functional parameters 1 to 8 and 9 to 16). The meaning of functional parameter 9 as a time in
seconds rests on that timing, not on a published definition.

This writes to a safety function of the window, and the hub knows nothing of the frame beyond what the remote sent.

## Decision

- **A hub action, `open_in_rain_device`, sends exactly the remote's two commands**: the first, then, only after the
  window acknowledged it, the move to 50 %. Each goes through the hub's normal authenticated exchange. A refusal or
  no answer to the first ends the action, and the second is not sent.
- **The action takes no duration and no position.** The values are the remote's own, 900 and 50 %, as named
  constants. A free value would send the window a command nobody has seen it take.
- **Only a device whose type-table row carries the rain-override capability takes it** (ADR 0059); every other
  device gets a refusal and nothing is sent.
- **It is experimental** until the reporter's window has taken it from the hub and closed again by itself after the
  time, with a capture in the corpus. That condition was met in 2026-12: the reporter's CVP 060090 acknowledged both
  commands from the hub, opened to 50 % and closed again by itself after about 15 minutes
  ([issue #272](https://github.com/laberning/home_io_control/issues/272)), and the hub's commands with the window's
  replies are corpus `velux_window_exchange_rain_override_by_hub`.
- `force_open_device` stays as it is; its documentation points to the new action for a VELUX window in rain.

## Consequences

- A user can air a VELUX roof window in rain from Home Assistant as with the remote, for the remote's 15 minutes
  and to the remote's 50 %.
- The window closes again by its own rain protection when the time ends, as after the remote's command; the hub
  sends nothing for that. The cover's state follows through the status read on a limit change.
- A user who wants another duration or position cannot get it from the hub; that waits for evidence of what the
  window accepts.
- While the override runs, the window's minimum limit drops below the rain threshold (50 % after the remote's
  override, 0 % after the hub's) and, after the hub's own override, every limitation read equals the dry one. The hub
  therefore remembers its own override on the device record, RAM only: set when the window acknowledged the first
  command; over at the override time it sent plus one limitation time step, or when a status shows the cover closed and
  stopped. During that time the rain sensor stays on
  ([ADR 0050](0050-rain-is-read-by-an-opt-in-limitation-poll.md)) if the window took the move (or challenged it and left
  the exchange open) while the rain reading showed rain. In dry weather the action leaves the sensor alone.

## Considered options

- **Free duration and position arguments.** Rejected: only the remote's values have been seen to work, and a wrong
  value would act on a safety function.
- **Raising the priority of `force_open_device` further.** Rejected: it already uses the highest level, and the
  window refused it.
