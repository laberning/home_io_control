# ADR 0176: A unit with zones lists them in one entry, and a reading is addressed by its zone

<!-- doxygen-label: adr0176 -->

**Status:** Accepted, amends [ADR 0101](0101-device-readings-are-one-named-table-with-sources-and-one-codec-vocabulary.md) and [ADR 0172](0172-a-boilers-climate-card-is-built-on-its-readings-and-a-target-is-an-override.md) · **Recorded:** 2026-12

## Context

Some units heat or cool several zones, rooms or heating circuits, behind one radio address. An Atlantic Alfea heat
pump has up to two ([issue #244](https://github.com/laberning/home_io_control/issues/244)), an Atlantic Naia boiler
counts its zones ([issue #281](https://github.com/laberning/home_io_control/issues/281)), and a ducted Atlantic air
conditioner has one for each room, five in the reported house
([issue #339](https://github.com/laberning/home_io_control/issues/339)). The unit keeps most values of its zones side
by side: the entry of zone 2 follows the entry of zone 1.

A device is declared by one entry ([ADR 0102](0102-a-device-without-a-main-entity-is-declared-by-a-sensor-entry-and-its-data-object-readings-run-on-a-schedule.md)),
and every reading has one slot in the record of every device. The second zone of the heat pump is a pair of readings and
YAML keys of its own. Five rooms with seven values each would be 35 more of both.

## Decision

1. **One entry with a `zones:` list.** The `sensor:` entry that declares the unit takes `zones:`. An item has the number
   of its `zone:`, counted from 1, and the keys of that zone's readings, settings and `climate:` card. It may name a
   sub-device of its own. Values of the whole unit stay on the entry. Inside an item the room temperature is
   `temperature:`; the other keys keep their names.
2. **The device type table says how many zones a kind may have.** A kind without zones refuses the list. The number is
   what has been read on hardware: two on the heat pump, one on the boiler.
3. **A reading is addressed by reading and zone.** Zone 1 is the default and shares its fixed slot with the readings of
   a whole unit. The values of further zones are kept in a list that stays empty on every device that has none. A
   schedule entry, a read in flight, a read-back, a write step and an absent mark belong to one zone.
4. **A row says that its reading belongs to a zone, and how far apart the entries of two zones are.** A reading whose
   further entries are not known has no such distance and is refused for zone 2 and up. The computed entry must still be
   in the read recipe or the write table, so a zone never widens an allowlist.
5. **The flat keys of a zone's values are deprecated** on the heat pump and the boiler, `zone_2_temperature:` and
   `zone_2_heating_target:` included ([ADR 0069](0069-a-config-key-is-retired-in-two-stages.md)). They are turned into the
   list before the entry is validated, so one form reaches the code generation, and one warning per entry shows the list to
   write. An entry with both forms is refused.

## Consequences

- A further unit with zones needs its type-table row, its recipe and its reading rows; no key or slot per zone.
- The same names on the same sub-device give the same entities in either form.
- The frames sent to the heat pump and the boiler do not change.
- A boiler with one zone also gets a list, with one item.

## Considered options

- **One entry per zone with the same `io_device_id`.** Rejected: it gives up the one entry per device of ADR 0102 and
  repeats the type and the settings for each room.
- **Numbered keys** (`zone_3_temperature:`). Rejected: keys, readings and slots grow with every zone.
- **Keep the flat keys as a short form for one zone.** Rejected: two forms of one setting, for good.
- **A fixed slot for each zone of each reading.** Rejected: every shutter would carry the memory of the largest unit.
