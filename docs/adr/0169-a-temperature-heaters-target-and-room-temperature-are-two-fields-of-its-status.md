# ADR 0169: A temperature heater's target and room temperature are two fields of its status

<!-- doxygen-label: adr0169 -->

**Status:** Accepted, amends [ADR 0057](0057-temperature-setpoints-travel-in-the-main-parameter.md) (which field of the
status carries the setpoint, and that there is no room temperature) · **Recorded:** 2026-12

## Context

A heating temperature interface (node type 14) and a generic heat pump (node type 22, subtype 0) take a temperature or
a named setpoint as their main parameter. Their status reply carries that parameter twice, as a target and as a current
value. The hub reads both fields for covers. For these two heaters ADR 0057 took the setpoint from the current value.

The public KLF 200 specification keeps the two apart: a target always holds the last stored target of a command (§13.3).
For a cover the current value is where it is now. For a heater commanded with a temperature, the matching meaning is the
temperature it has now.

Showing that value as the target does harm on a thermostat: `heat` sends the target the card shows, so it could command
the temperature the room already has. No capture or report of either device exists.

## Options considered

- **Wait for a status read from an owner.** Rejected: nobody is known to have one, and until then the card keeps the
  reading that does harm if it is wrong.
- **Use the current value when the target field holds nothing usable.** Rejected: that brings the same harm back.
- **Target and preset from the target field, the room temperature from the current one** (chosen).

## Decision

1. **The heating profile says so.** Only the two profiles commanded with a temperature read their target and preset from
   the target field, and a room temperature from the current one. Nothing branches on a node type.
2. **One temperature scale for both fields**, including the range a thermostat's entry sets.
3. **The current value never stands in for the target.** A target field with neither a temperature nor a known preset
   leaves the card's target as it was.
4. **A current value that is no temperature shows no room temperature.** A room temperature alone says nothing about the
   mode or the target: a device that is off has one too. It neither shows `heat` nor ends the display of a command.
5. **Water heaters stay as they are.** An Atlantic water heater reports its set temperature as the current value
   (capture `atlantic_calypso_probe_status_mp_fp`, [issue #198](https://github.com/laberning/home_io_control/issues/198)).

## Consequences

- If a device uses the fields differently, the card shows a wrong room temperature, but `heat` still does not send it.
- Both cards stay experimental and untested. A status read before and after a target command from an owner settles it.
