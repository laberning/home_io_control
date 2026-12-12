# ADR 0161: A boiler's climate card is built on its readings, and a target is an override

<!-- doxygen-label: adr0161 -->

**Status:** Accepted · **Recorded:** 2026-12

## Context

An Atlantic Naia boiler is declared by a `sensor:` entry
([issue #281](https://github.com/laberning/home_io_control/issues/281)). Its rows read the zone temperature, the
target in force and the heating mode, and write the heating mode and an override of the target. The climate entity
of a heater is driven by a heating profile, which the heater controller plans and reads back within one request
through registers or an EXECUTE. The boiler's reads are transfer reads that the hub schedules between loop passes, and a
device is declared by one entry only.

On a register heater a target in `heat` changes the comfort setpoint, and the hub reads the heater's mode before it
plans a target ([ADR 0092](0092-a-target-set-in-auto-is-a-temporary-override.md)). The boiler cannot be read inside a
write.

## Decision

- **The card is the `climate:` key of the boiler's `sensor:` entry**, an entity over the boiler's rows. It reads the
  zone temperature, the target in force and the heating mode on their own schedules.
- **The mode is the heating mode.** Stop shows as off, scheduling as auto, comfort and eco as heat. Off writes stop,
  heat writes comfort and auto writes scheduling.
- **A target is always an override**: the override target, then the start. Nothing is read before the write.

## Consequences

- A target never changes the comfort and eco targets, which their numbers set. It holds for the length of the override,
  in every mode: an override started in eco and in scheduling on hardware.
- While heating is stopped the boiler runs no override, so a target then changes nothing.

## Considered options

- **A heating profile with a data-object path.** Rejected: every profile function plans and reads registers within
  the request, for one kind.
- **The comfort or eco target in `heat`, as ADR 0092 does.** Rejected: it needs the mode before the write, and a
  stored mode can be 10 minutes old.
