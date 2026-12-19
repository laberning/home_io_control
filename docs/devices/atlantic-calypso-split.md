# Atlantic Calypso Split V2 water heater
<!-- doxygen-label: dev_atlantic_calypso_split -->

A heat-pump water heater with an outdoor unit and an electric backup element, sold by Atlantic. It
speaks IO-Homecontrol two-way and reports the same node type, subtype, name and brand as the
[Atlantic Calypso Connecté](atlantic-calypso.md), so only the YAML can tell them apart. It is declared
with `io_model: calypso_split`, which gives it the readings of its two temperature probes and its
operating hours, gives it a target in three fixed steps, and reads whether the heat pump runs from the
byte this heater uses for it. Two units are reported on SX1262 boards: a 200 L one (commercial code 232515,
[issue #308](https://github.com/laberning/home_io_control/issues/308)) and one next to a Cozytouch bridge ([issue #313](https://github.com/laberning/home_io_control/issues/313)); see
[Water heaters](../configuration/water-heater.md) for the options.

## What works

| Capability | Status |
|---|---|
| Pairing | ✅ Discover & Pair on one unit, the key of a Cozytouch bridge ([Key extraction](../key-extraction.md)) on the other. A connectivity reset on the heater gives it a new address, so pair it again |
| Water temperature | ✅ Read: the main probe, which sits low in the tank on the 200 L unit; it is the card's temperature unless you choose the top probe, and the `water_temperature:` sensor shows it too |
| Mode | ✅ Read and set: the display follows all three modes, and a mode chosen on the display shows at the next poll |
| Energy since installation | ✅ Read; it matches the display |
| Boost | ✅ Read and written |
| Electric backup running | ✅ Read |
| `heating:` sensor, on while the heater heats | ✅ Read: on with the heat pump alone and in a boost, off after the cycle; one unit. With the element alone it follows the element, which is experimental |
| `top_temperature:` | ✅ Read: the probe at the top of the tank; matches the heater's menu on both units |
| `current_temperature_probe: top` | ✅ The card shows the top probe, which the hub then reads at every poll |
| `air_temperature:` | ✅ Read: the air the heat pump draws in; matches the heater's menu on both units |
| `heat_pump_hours:` and `electric_backup_hours:` | ✅ Read: the heat pump's and the element's operating hours; they match the heater's menu on both units |
| `tank_size:` | ✅ Read: 200 L on both units |
| `anti_legionella:` | ✅ Read: the cycles a month, 0 while they are off; follows the heater's menu ([issue #308](https://github.com/laberning/home_io_control/issues/308)) and matches the second unit ([issue #313](https://github.com/laberning/home_io_control/issues/313)) |
| Away | ✅ Read and written from the card; runs until turned off |
| `clock_difference:`, the heater's clock against the hub's time | ✅ Read: the clock register answers with its weekday as `FF` ([issue #308](https://github.com/laberning/home_io_control/issues/308)) |
| Clock from the hub (`sync_clock:`) | ✅ One reporter: the heater takes the write and keeps its time slots ([issue #308](https://github.com/laberning/home_io_control/issues/308)). Read first, written only when more than a minute off. See [The clock of a water heater](../configuration/water-heater.md#the-clock-of-a-water-heater) |
| `heating_slots:` | ✅ Read and written: the display shows the slots set from Home Assistant, and a change on the display shows at the next poll ([issue #308](https://github.com/laberning/home_io_control/issues/308)); the slots read on the second unit match its display. The first slot runs 4 to 12 hours and a second at least 2 hours. See [Heating slots and operating range](../configuration/water-heater.md#heating-slots-and-operating-range) |
| `operating_range:` | ✅ Read and written: the display follows a range chosen in Home Assistant ([issue #308](https://github.com/laberning/home_io_control/issues/308)). Same page |
| Target temperature | ✅ Read and written in the heater's three steps, 50, 52 and 55 °C (3, 4 and 5 showers on the display, the same on both units); 55 °C in automatic mode, none away |
| Heat pump running (`heat_pump_running:`, `heating_source:`) | ⚠️ Read from the heating register's first byte, which was set with the heat pump alone and in a boost and clear with the element alone (one unit, [issue #308](https://github.com/laberning/home_io_control/issues/308)) |

The hub reads the registers behind `top_temperature:`, `air_temperature:`, `heat_pump_hours:`,
`electric_backup_hours:`, `tank_size:` and `anti_legionella:` only for the sensors you declare, and the top probe also when the card shows it. The heater answers the evaporator register of the
Connecté empty, so `evaporator_temperature:` is refused on this model.

## Configuration

```yaml
water_heater:
  - platform: home_io_control
    name: "Hot water"
    io_device_id: "A1B2C3"
    io_device_type: domestic_hot_water
    io_subtype: 0
    io_model: calypso_split
    current_temperature_probe: main   # or top, to show the top of the tank on the card
    # Optional companions:
    energy:
      name: "Hot water energy"
    heating:                          # on while the heater heats
      name: "Hot water heating"
    heat_pump_running:
      name: "Hot water heat pump"
    electric_backup_running:
      name: "Hot water electric backup"
    water_temperature:                # the main probe, whichever one the card shows
      name: "Hot water main temperature"
    top_temperature:
      name: "Hot water top temperature"
    air_temperature:
      name: "Hot water air temperature"
    heat_pump_hours:
      name: "Hot water heat pump hours"
    electric_backup_hours:
      name: "Hot water electric backup hours"
    tank_size:
      name: "Hot water tank size"
    anti_legionella:                  # cycles a month
      name: "Hot water anti-legionella cycles"
    boost:                            # a switch
      name: "Hot water boost"
```

The hub recognises a Split by its reference: a Calypso Split V2 answers the product number `F722801`. Discover
& Pair and Scan Paired Devices then print the block with `io_model: calypso_split`, and the check after boot
logs that line for a Split declared without it. A Split with another reference prints a block without `io_model`
and the log asks you to report the number ([issue #313](https://github.com/laberning/home_io_control/issues/313)):
add `io_model: calypso_split` by hand.

## What you get in Home Assistant

The card shows the water temperature, the mode, boost and away as on the
[Calypso Connecté](atlantic-calypso.md). What the Connecté's display calls ECO is "renewable energy only"
here: manual with it on is `heat_pump`, and with it off `performance`. The target range is 50 to 55 °C, and the heater has exactly
three targets in it: 50, 52 and 55 °C. The card shows the heater's setting in a manual mode and 55 °C in
automatic mode, where the heater's setpoint is fixed at 55 °C and cannot be changed, as its user manual says
(issue #308). While away it shows none, as on the Calypso Connecté.

The card offers every whole degree from 50 to 55 °C, because Home Assistant takes one step size and these
steps are uneven. A target set from Home Assistant in a manual mode goes to the nearest of the three, and
halfway between two to the higher one: 51 °C becomes 52 °C and 53.5 °C becomes 55 °C. A value below 50 °C or above 55 °C is not
sent. A target set in automatic mode or away is not sent, and the log says why. The card's current
temperature is the main probe unless you set `current_temperature_probe: top`; each probe is also a sensor of its
own, `water_temperature:` and `top_temperature:`.

The three steps are those of the two reported units. A heater that reports another value as its target
shows no target and logs a line at debug level; another tank size is a new report.

## Limits

- **The card's temperature is the main probe by default, which sits low in the tank on the 200 L unit.** It falls to
  about 14 °C after one shower while the top of the tank is still at about 50 °C. Set
  `current_temperature_probe: top` to show the top probe on the card and see how much hot water is left, or add
  `top_temperature:` for a sensor beside the card (issue #308). While the chosen probe has no value, the card
  shows no temperature.
- **A heater whose clock was reset heats at the wrong hours.** The same unit had fallen back to
  a date in 2017, which moved its heating slots by about six hours. Add `clock_difference:` to see how far the
  clock is off, and `sync_clock: true` to have the hub set it; both need `time_id:` on
  the hub. Without `sync_clock:`, set the clock on the panel (issue #308).
- **Without `io_model: calypso_split`** the heat pump sensor stays off while the heat pump runs, and the
  card offers a target on the Calypso Connecté's scale that shows no value; a target set there in a manual mode is sent
  on that scale, which this heater does not read the same way. `heating:` then stays off while the element heats
  alone.
- **The main parameter `CAE6` is no target.** One heater reported it within minutes after
  anti-legionella was switched on in automatic mode, and until the next mode change. It did not heat toward
  it: the heating cycle that followed stopped at 55.3 °C on the main probe. In automatic mode the card shows the fixed
  55 °C, and the hub logs a debug line.
- **An anti-legionella cycle heats above the 55 °C the card shows in automatic mode.** One cycle, with the element
  alone, reached 62.4 °C (issue #308).
- **The display sets a heating slot as a start and a duration; `heating_slots:` takes a start and an end.** A second
  slot shorter than 2 hours is refused before anything is sent, as the display offers no shorter one and the heater
  refused 1.5 hours. It took one of 2.5 hours, which its display then showed (issue #308).
- **The first heating slot runs 4 to 12 hours and both together at least 8**, as the Calypso Split's user manual says.
  The owner who linked it finds that it fits, but is not certain that it is the one for this heater (issue #308). The
  hub keeps these limits and the general 14 hours in total, and refuses other slots before anything is sent.

## Help confirm this product

If you own this heater, these answers help:

- The targets the display offers on a tank size other than 200 L.
- A DEBUG log line of the heating register read while the element heats alone, for the test captures.

## Evidence

One Atlantic Calypso Split V2 200 L, read and commanded beside its installer menu and display, on an SX1262
board ([issue #308](https://github.com/laberning/home_io_control/issues/308)): the modes, away, boost, the
targets 50, 52 and 55 °C, and 51 and 54 °C, which became 52 and 55 °C. A second unit on a LilyGO T3-S3 confirmed
the readings, the three mode names and the three targets of the display
([issue #313](https://github.com/laberning/home_io_control/issues/313)). The register replies are in the
corpus as `atlantic_calypso_exchange_split_v2_register_read`, and two status replies, at rest and while the
heat pump runs, as `atlantic_calypso_probe_split_v2_status_fp_high`. The heating register with the element alone
(byte 0 clear, byte 2 set) is the reporter's sensor states in the issue, not a recorded frame. The target's three main parameters,
`ADEA`, `B982` and `C800`, and the heater's adjustment of a written value to the nearest step (result code 10)
are the reporter's reads and writes in the issue, not recorded frames.

## See also

- [Atlantic Calypso Connecté water heater](atlantic-calypso.md)
- [Atlantic Explorer V4 water heater](atlantic-explorer-v4.md)
- [Heaters and water heaters in Home Assistant](../heating.md)
- [Water heaters](../configuration/water-heater.md)
- [Supported devices](../supported-devices.md)
