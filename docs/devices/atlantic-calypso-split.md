# Atlantic Calypso Split V2 water heater
<!-- doxygen-label: dev_atlantic_calypso_split -->

A heat-pump water heater with an outdoor unit and an electric backup element, sold by Atlantic. It
speaks io-homecontrol two-way and reports the same node type, subtype, name and brand as the
[Atlantic Calypso Connecté](atlantic-calypso.md), so only the YAML can tell them apart. It is declared
with `io_model: calypso_split`, which gives it the readings of its two temperature probes and its
operating hours, and takes away what it does not report: a heat pump flag and a target. One 200 L unit
is reported on an SX1262 board ([issue #308](https://github.com/laberning/home_io_control/issues/308)); see
[Water heaters](../configuration/water-heater.md) for the options.

> [!NOTE]
> Everything beyond the water temperature, mode, energy, boost and the electric backup sensor rests on
> one unit and is experimental until a second unit confirms it.

## What works

| Capability | Status |
|---|---|
| Pairing | ✅ Discover & Pair, one unit. A connectivity reset on the heater gives it a new address, so pair it again |
| Water temperature | ✅ Read; it is the probe at the bottom of the tank |
| Mode read-back | ✅ Read in automatic mode, shown as `eco`; the manual modes and setting the mode are not confirmed on this heater |
| Energy since installation | ✅ Read; it matches the display |
| Boost | ✅ Read and written |
| Electric backup running | ✅ Read |
| `heating:` sensor, on while the heater heats | ⚠️ Experimental: read from the heating register, which reads 1 while the heat pump runs and during a boost, one unit |
| `top_temperature:` | ⚠️ Experimental: the probe at the top of the tank; 49.3 °C matched the installer menu, one unit |
| `air_temperature:` | ⚠️ Experimental: the air the heat pump draws in; 11.0 °C matched the installer menu, one unit |
| `heat_pump_hours:` and `electric_backup_hours:` | ⚠️ Experimental: the heat pump's and the element's operating hours; 3931 and 565 matched the installer menu, one unit |
| Away | ⚠️ Not confirmed on this heater |
| Target temperature | ❌ Not offered: the main parameter of the heater's status reply lies on no target scale the hub knows |
| Heat pump running (`heat_pump_running:`, `heating_source:`) | ❌ Not offered: the heater does not set the heat pump flag while the heat pump runs; use `heating:` |

## What the card shows

The card shows the water temperature, the mode, boost and away as on the
[Calypso Connecté](atlantic-calypso.md), and offers no target. A target set from Home Assistant is not
sent, and the log says why. The card's current temperature stays the bottom probe; the top probe is
the separate `top_temperature:` sensor.

## Working YAML

```yaml
water_heater:
  - platform: home_io_control
    name: "Hot water"
    io_device_id: "A1B2C3"
    io_device_type: domestic_hot_water
    io_subtype: 0
    io_model: calypso_split
    # Optional companions:
    energy:
      name: "Hot water energy"
    heating:                          # on while the heater heats
      name: "Hot water heating"
    electric_backup_running:
      name: "Hot water electric backup"
    top_temperature:
      name: "Hot water top temperature"
    air_temperature:
      name: "Hot water air temperature"
    heat_pump_hours:
      name: "Hot water heat pump hours"
    electric_backup_hours:
      name: "Hot water electric backup hours"
    boost:                            # a switch
      name: "Hot water boost"
```

Discover & Pair and Scan Paired Devices print a `water_heater:` block without `io_model`. Add
`io_model: calypso_split` by hand.

## Known quirks

- **Without `io_model: calypso_split`** the heat pump sensor stays off while the heat pump runs, and the
  card offers a target on the Calypso Connecté's scale that shows no value; a target set there in a manual mode is sent
  on that scale, which this heater is not known to read the same way.
- **The heating register is the only sign that the heat pump runs.** `heating:` is on while the heat
  pump runs alone and during a boost, when the element runs too.

## What to report

If you own this heater, these answers help:

- Whether the top temperature, the air temperature and the hours match the installer menu on your unit.
- What the display shows for the target in each mode, and what the heater reports as its target.
- Whether away works from Home Assistant.

## Evidence

One Atlantic Calypso Split V2 200 L, read beside its installer menu and display, on an SX1262 board
([issue #308](https://github.com/laberning/home_io_control/issues/308)). The register replies are in the
corpus as `atlantic_calypso_exchange_split_v2_register_read`, and two status replies, at rest and while the
heat pump runs, as `atlantic_calypso_probe_split_v2_status_fp_high`.

## See also

- [Atlantic Calypso Connecté water heater](atlantic-calypso.md)
- [Atlantic Explorer V4 water heater](atlantic-explorer-v4.md)
- [Heaters and water heaters in Home Assistant](../heating.md)
- [Water heaters](../configuration/water-heater.md)
- [Supported devices](../supported-devices.md)
