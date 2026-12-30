# ADR 0172: A boiler's climate card is built on its readings, and a target is an override

<!-- doxygen-label: adr0172 -->

**Status:** Accepted, amended by [ADR 0176](0176-a-unit-with-zones-lists-them-in-one-entry-and-a-reading-is-addressed-by-its-zone.md) · **Recorded:** 2026-12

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
- **The mode is the heating mode.** Stop and absence show as off, comfort, eco and manual as heat, internal and
  external scheduling and auto as auto, so every mode the boiler reports has a place on the card. Off writes stop,
  heat writes comfort and auto writes internal scheduling; the other modes are only shown.
- **A target is always an override**: the override target, then the start. The start is sent only when the boiler
  acknowledged the target, so an override never runs to a target that was lost. Nothing is read before the write.

## Consequences

- A target never changes the comfort and eco targets, which their numbers set. It holds for the length of the override;
  overrides started in eco and in scheduling are confirmed on hardware.
- While heating is stopped the boiler runs no override, so a target then changes nothing.
- The card cannot end an override. The `override:` switch of the same entry does.
- The modes that are only shown rest on the boiler owner's table of the mode entry; a zone in one of them has not been
  shown on the card yet.

## Considered options

- **A heating profile with a data-object path.** Rejected: every profile function plans and reads registers within
  the request, for one kind.
- **The comfort or eco target in `heat`, as ADR 0092 does.** Rejected: it needs the mode before the write, and a
  stored mode can be 10 minutes old.
