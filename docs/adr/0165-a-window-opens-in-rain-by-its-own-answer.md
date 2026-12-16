# ADR 0165: A window opens in rain by its own answer, through one action

<!-- doxygen-label: adr0165 -->

**Status:** Accepted, amends [ADR 0154](0154-a-windows-rain-protection-is-lifted-only-the-way-its-remote-does-it.md)
(the action starts with a normal open, and `force_open_device` refuses a window with a rain sensor) ·
**Recorded:** 2026-12

## Context

An automation that airs a room had to choose between two actions, each right in one kind of weather. A normal open is
refused in rain. `open_in_rain_device` ([ADR 0154](0154-a-windows-rain-protection-is-lifted-only-the-way-its-remote-does-it.md))
opens to 50 % only, also in dry weather. The choice needs the rain sensor, which is as old as the last poll, so a shower
between two polls makes it wrong. `force_open_device` sounds like the action for both cases and is not: a VELUX INTEGRA
CVP 060090 in rain answered it six times with result code 9 and stayed closed
([issue #272](https://github.com/laberning/home_io_control/issues/272)).

Result code 9, "parameter limitation adjustment", says the window kept to a limit of its own. It is not a lock that a
higher priority gets past. The same window gives the same code to the plain open of its own remote, and the remote then
asks the user to confirm and sends the override. The window's answer tells the two kinds of weather apart at the moment
it matters.

## Options considered

- **Let `force_open_device` fall back to the override.** Rejected: it would open windows in rain for automations that
  were refused until now, and it sends at the highest priority level, above a rain sensor's. Whether a window opened
  that way still closes when rain starts is not known.
- **Let the normal open do it, by a cover option.** Rejected: every schedule, scene and voice command would then open
  the window in rain.
- **Read the limit first, then choose.** Rejected: the answer to the open carries the same information, one exchange
  earlier.
- **Let `open_in_rain_device` start with a normal open** (chosen).

## Decision

1. **`open_in_rain_device` opens a window in any weather.** It sends the normal open, at the normal priority. A window
   that takes it opens fully, and nothing more is sent.
2. **Only result code 9 leads to the override.** The hub then sends the two commands of ADR 0154, with the remote's
   900 seconds and 50 %. A refusal with another code, no answer, or an exchange the window never closed ends the action,
   and no override is sent.
3. **While the hub's own override runs, the normal open is skipped.** The window then reports no limit and could take a
   full open in rain. The action goes straight to the two commands of the override. The hub remembers its override for
   this whatever the rain reading shows, since a window may have no rain poll or one that is behind the weather.
4. **The result says which way it went**: the normal open, or the override with its 50 % and 15 minutes.
5. **`force_open_device` refuses a window with the rain-override capability** and names `open_in_rain_device`. Nothing is
   sent. On every other cover it stays what it is: an open at the highest priority, experimental, for a device that a
   sensor may hold.

## Consequences

- One action airs a room from an automation, with no look at the rain sensor. Calling it is still the explicit consent
  to open in rain; the normal open stays refused.
- In dry weather the action opens the window fully, where it stopped at 50 % before.
- An automation that calls `force_open_device` on such a window gets an error and has to change.
- In rain the action costs one more exchange.
- The sequence rests on one window model. Another window that limits itself with another code would not get the override.
