# ADR 0168: A water heater's two heating slots are written together, after a read

<!-- doxygen-label: adr0168 -->

**Status:** Accepted, amends [ADR 0105](0105-every-device-value-write-is-judged-by-one-rule-per-register.md) (a register
that holds more than one number); amended by [ADR 0174](0174-a-product-row-may-raise-a-water-heaters-minimum-slot-total.md) · **Recorded:** 2026-12

Builds on [ADR 0110](0110-a-device-values-row-says-how-it-is-written-too.md) (a value's row says how it is written) and
[ADR 0164](0164-a-heat-pump-water-heaters-clock-is-read-before-it-is-set.md) (the clock the slots run on).

## Context

A heat-pump water heater of the Atlantic family can limit its heating to two daily time slots. Owners want to set them
for an off-peak tariff or their own solar power
([issue #311](https://github.com/laberning/home_io_control/issues/311)).

Two registers of family `0x00` hold this. Both were read on a Calypso Connecté
([issue #198](https://github.com/laberning/home_io_control/issues/198)) and a Calypso Split V2
([issue #308](https://github.com/laberning/home_io_control/issues/308)):

- `0x000B`, eight bytes: start and end of the first slot, then of the second, each as hour and minute. An end before
  its start is on the next day. An end equal to its start means the slot is off.
- `0x000A`, one byte, the operating range: whether the heat pump and the electric element heat around the clock, with
  the off-peak signal or in the slots. The display of the Connecté confirmed 4 (both around the clock), 2 (heat pump
  around the clock, element off-peak) and 1 (both in the slots).

The manual of the Explorer V4 limits the first slot to 4 to 14 hours and both together to 8 to 14 hours. The manual of
the Calypso Split limits the first slot to 4 to 12 hours and asks for at least 8 hours in total; the owner of a Split V2
linked it and found that it fits, without being certain that it is the one for that heater (issue #308). The
display of a wall-mounted Calypso V2 asks for at least 12 hours in total
([issue #313](https://github.com/laberning/home_io_control/issues/313)); for a Calypso Connecté no limits are known.
Both registers have been written on a Calypso Split V2 (issue #308) and on a Thermor Aeromax VM100, sold as the
wall-mounted Calypso V2 ([issue #309](https://github.com/laberning/home_io_control/issues/309)), and nobody has read
them on an Explorer V4.

## Options considered

- **Four time entities.** Rejected: the heater takes both slots in one write and the limits hold for both together, so
  changing one time after the other passes through slots the heater's own menu does not allow.
- **A hub action with both slots.** Rejected: it shows nothing, and needs a second entity to see the result.
- **One text entity with both slots** (chosen). It shows and sets them, and an automation can write it.

## Decision

1. **One capability for both registers.** `DeviceFeature::HOT_WATER_HEATING_PROGRAM` is on the water heater's normal
   entry, on `calypso_split` and on `explorer_v4`.
2. **`heating_slots:` is one text**, for example `22:00-10:00, 16:00-18:00`, with `off` for a slot that is off. Both
   slots are written as the eight bytes in one frame and read back. The entity shows what the heater holds.
3. **Slots outside the heater's limits are not sent.** The Explorer V4 manual's limits are the general ones. A model
   whose own limits are known differs through a capability: `DeviceFeature::HOT_WATER_FIRST_SLOT_TO_12_HOURS` keeps
   the first slot of `calypso_split` to at most 12 hours. `heating_slot_limits()` is the one place that turns
   capabilities into limits; a product row may raise the total ([ADR 0174](0174-a-product-row-may-raise-a-water-heaters-minimum-slot-total.md)). Times are full or half hours, the only ones seen. A second slot that is not off runs at
   least 2 hours: a Calypso Split V2 refused 1.5 hours and took 2, the shortest its display offers (issue #308). A
   refused text is logged with its reason, and the entity keeps the heater's value.
4. **`operating_range:` is a select with five ranges**, an ordinary reading with a write row (ADR 0105, ADR 0110). The
   code 3 (heat pump around the clock, element in the slots) was kept by a Thermor Aeromax VM100, which answered a
   write of 0 (both off-peak) with the range it held (issue #309); no heater has kept code 0.
5. **No write before a valid read.** Until the heater has answered a register with a valid value since the last
   restart, the hub does not write it. A heater that answers it empty is logged once and never written. A value that is
   none of the five ranges, or no time of day, is logged once and not written over; the register stays read.
6. **Read only when declared.** A heater without the key costs no extra frame.

## Consequences

- The slots can follow a tariff or a forecast, and the heater keeps to them while Home Assistant is down.
- Slots count only in a range that uses them, and they run on the heater's clock.
- A range that waits for the off-peak signal may not heat on an installation without that signal. The documentation
  warns about it.
- A heater that offers fewer ranges may keep its old one. The select then shows the old one after the read-back.
- Both writes are confirmed on a Calypso Split V2 and experimental on the other kinds.
- The wall-mounted Calypso V2 is declared without a model, like the Connecté, so the capabilities alone do not give its
  12-hour total; its product number does, once the heater has answered it ([ADR 0174](0174-a-product-row-may-raise-a-water-heaters-minimum-slot-total.md)). A total the heater does not take shows as the old slots after the read-back.
