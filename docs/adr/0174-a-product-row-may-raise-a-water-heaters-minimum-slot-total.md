# ADR 0174: A product row may raise a water heater's minimum slot total

<!-- doxygen-label: adr0174 -->

**Status:** Accepted, amends [ADR 0167](0167-a-device-suggests-its-model-and-the-yaml-declares-it.md) (a row leads
to a model only, and every kind with a product number row is asked after boot) and
[ADR 0168](0168-a-water-heaters-two-heating-slots-are-written-together-after-a-read.md) (the limits of a slot
write) · **Recorded:** 2026-12

## Context

The hub keeps general limits for a write of a water heater's two heating slots: the first slot runs 4 to 14 hours and
both together 8 to 14 hours, from the Explorer V4's and the Calypso Split's manuals
([ADR 0168](0168-a-water-heaters-two-heating-slots-are-written-together-after-a-read.md)). The wall-mounted Atlantic
Calypso V2, also sold as the Thermor Aeromax VM100, asks for at least 12 hours in total. Its display enforces that
([issue #313](https://github.com/laberning/home_io_control/issues/313)), and the heater answers a shorter write from
the hub with the slots it holds: writes of 8, 9 and 10 hours in total came back unchanged, and one of 12 hours was kept
([issue #309](https://github.com/laberning/home_io_control/issues/309)). The hub then shows the old slots and a
warning, and its own refusal message names an 8-hour minimum the heater does not accept.

This heater is declared without `io_model:` and shares its type, subtype and capabilities with the Calypso Connecté,
whose 8-hour limit is the general one. What tells it apart is its product number, `E722803`, which the hub already asks
after boot to check the declared model
([ADR 0167](0167-a-device-suggests-its-model-and-the-yaml-declares-it.md)). By that ADR a product row leads to a
model and to nothing else.

The first product number row of an electric heater (`0x34/1`, a Thermor Riviera 2 towel dryer answering `E725008`,
[issue #334](https://github.com/laberning/home_io_control/issues/334)) would make every heater of that kind, each
AGILIA radiator and towel dryer, answer one more request at each boot, although the poll's own model check
(the towel dryer's mode register) already covers that kind.

## Decision

1. **A product row may raise the minimum total of a water heater's heating slots.** The row carries the minimum in
   hours, 0 for none. The limit a write keeps is the larger of the general minimum and the row's. `E722803` sets 12
   hours.
2. **The hub applies it once the heater has answered that number** in the check after boot, and keeps it on the
   device record until the next boot. Before the answer, and for a heater that never answers, the general limits
   apply.
3. **Only a limit, never a capability.** A row still leads to one model and the type table still decides what a device
   can do. The row's minimum tightens a write the device already offers and changes no entity, no option and no frame
   the hub sends for anything else.
4. **The check after boot skips a kind the poll already checks.** A kind with a product number row is asked for its
   number after boot unless it also has a row that a register decides, because the poll reads that register and
   checks the model itself. The `0x34/1` heaters, with the towel dryer's mode register, are not asked at boot; pairing
   and the scan still ask them, so their rows name the model in the suggested YAML.

## Considered options

- **A model of its own for the wall-mounted heater.** Rejected: its capabilities are those of the Connecté, and
  [ADR 0167](0167-a-device-suggests-its-model-and-the-yaml-declares-it.md) gives a model only where the capabilities
  differ. Users would have to declare a model to get a limit.
- **Document the 12 hours and leave the check to the user.** Rejected; it was the previous state. A second owner wrote a shorter slot,
  got the hub's 8-hour message and asked whether the heater was wrong.
- **Ask every kind with a product number row after boot.** Rejected for the `0x34/1` heaters: one more request per
  radiator and boot, for a model the poll already checks.

## Consequences

- On a wall-mounted Calypso V2 the hub refuses a slot text under 12 hours once the heater has answered its number, and
  says "12 to 14 hours".
- A slot write right after boot, before that answer, is judged by the general limits only.
- A heater that answers another number, or none, keeps the general limits.
- A Riviera 2 is recognised as a towel dryer from its number at pairing and in a scan, and no `0x34/1` heater sends a
  product number request after boot.
- A new limit of this kind is one field of a row, with the issue or capture it rests on.
