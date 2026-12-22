# ADR 0175: A cover that only opens and closes shows its last state until the first reading

<!-- doxygen-label: adr0175 -->

**Status:** Accepted · **Recorded:** 2026-12

## Context

A garage door or gate opener of subtype 58 has no positions in between: the cover shows closed when the device reports
fully closed and open for every other report, because a door stopped half-way reports an unknown position
([issue #163](https://github.com/laberning/home_io_control/issues/163)). After a restart, Home Assistant showed two
such covers, a Somfy Serenia 700 io and an Elixo Smart io, as unavailable, then open, then closed, although both doors
were closed the whole time ([issue #244](https://github.com/laberning/home_io_control/issues/244)). The passage
through open fires automations that watch the door.

The open does not come from the hub alone. In ESPHome a cover's position starts at open, and when Home Assistant
connects, the native API sends the state of every cover, whether the cover has published one or not. A cover has no
unknown state over the API. So a cover that publishes nothing before its first reading still reaches Home Assistant as
open.

ESPHome's cover saves its position on every state it publishes, once the cover has asked for its stored state at
setup. Its template cover restores that state at setup, chosen by a platform option.

## Decision

1. **A cover without intermediate positions restores its last published state at setup** and shows it until the device
   reports. It uses ESPHome's cover restore unchanged: the stored state, its save on every publish and its write to
   flash belong to ESPHome.
2. **An update without a position does not replace a shown state before the first reading.** A failed first read or a
   link-health change leaves the restored state standing. Once the device has reported a position, an unknown one
   shows open as before.
3. **No option.** The restore is always on for these covers. Without a stored state the cover starts open, as
   ESPHome's default.
4. **Covers with positions are unchanged.** They start at ESPHome's default too; restoring them is a separate decision.

## Considered options

- **Publish nothing until the first reading.** Rejected: Home Assistant receives ESPHome's default of open anyway.
- **Start at closed.** Rejected: a guess that is wrong for an open door and for every door after a new install.
- **A `restore_mode:` option like the template cover's.** Rejected for now: a door that comes back in its last state
  is what every report asks for, and nobody has asked for the open default.

## Consequences

- A door that was closed before a restart comes back closed, and an automation that watches it does not fire.
- A door moved while the hub was off shows its old state until the device reports, which a low-power opener does
  at its first read after boot.
- ESPHome writes the stored state to flash at its flash write interval, only when it changed: at most one write per
  door movement.
- A new install, or a cover whose name or ESPHome sub-device changed, starts open until the first reading: ESPHome
  keys the stored state on both.
