# ADR 0163: A water heater's card shows the tank probe the YAML names

<!-- doxygen-label: adr0163 -->

**Status:** Accepted, extends [ADR 0101](0101-device-readings-are-one-named-table-with-sources-and-one-codec-vocabulary.md)
(which reading the card shows can be chosen) · **Recorded:** 2026-12

## Context

An Atlantic Calypso Split V2 reports two water temperatures: register `0x0017`, the one every water heater of the family
answers and the card shows, and register `0x0018`, a probe at the top of the tank
([issue #308](https://github.com/laberning/home_io_control/issues/308)). On the reported 200 L unit the first falls to
about 14 °C after one shower while the top is still at about 50 °C. The first says how far the heating is, the second
how much hot water is left, and owners want one or the other on the card.

An ESPHome water heater has one current temperature and takes no further attributes, so the card cannot show both. Until
now the device's kind alone decides what a card shows.

## Options considered

- **Show the top probe on every Split V2.** Rejected: it changes the cards of existing configs, and the first register is
  what all heaters of the family have in common.
- **Leave the card and offer only the separate sensor.** Rejected: the card is what a dashboard and a voice assistant
  show, and it would keep reading 14 °C with a tank full of hot water.
- **Let the YAML name the probe** (chosen).

## Decision

1. **`current_temperature_probe:` names the probe the card shows**: `main`, the default, or `top`. Configs without the
   key are unchanged.
2. **The choice follows the probes a kind has, not its model.** `top` needs the capability
   `DeviceFeature::HOT_WATER_TOP_PROBE`; on any other kind it is refused when the YAML is checked. `main` is register
   `0x0017` and is accepted on every water heater.
3. **The names say what a probe is for the hub, not where it sits.** `main` is the temperature the heater's family
   reports as its water temperature. Where it sits in the tank is known for the reported 200 L unit only, so the name
   claims no height.
4. **The card shows the chosen probe or nothing.** While it has no value the card shows no temperature and never falls
   back to the other probe, which can be 35 degrees away.
5. **Both stay available as sensors.** `water_temperature:` shows the main probe and `top_temperature:` the top one,
   whatever the card shows.

## Consequences

- A further probe is one more name with its capability.
- The top probe is an optional register that is read only when asked for. Choosing it for the card asks for it, so it
  costs one read per poll and needs no `top_temperature:` sensor.
- A heater that answers the top probe empty leaves the card without a temperature, and the hub does not ask that
  register again until the next restart, as for every register read only when asked for.
