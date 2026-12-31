# Atlantic Alfea heat pump
<!-- doxygen-label: dev_atlantic_heat_pump -->

An air-to-water heat pump sold by Atlantic, with heating zones and a hot-water tank, that a TaHoma
Switch or a Cozytouch reads over IO-Homecontrol (node type `0x16`, subtype 1). The hub reads its
heating, hot-water, cooling and total energy counters, in whole kilowatt-hours, the temperature and
target of both zones, the hot-water target and, experimentally, the outdoor temperature its sensor
measures and the saved hot-water Comfort and Eco targets. It also shows and sets the saved
comfort and eco temperatures of each heating zone. It does not set a mode or a hot-water preset.
Three installations are reported
([issue #244](https://github.com/laberning/home_io_control/issues/244)): an Atlantic Alfea Duo
Extensa A.I. with two heating zones on an SX1276 board, an Alféa Extensa Duo A.I. 5 kW with one
heating zone on a Heltec V3 (SX1262), and an Alfea Extensa Duo A.I. with two zones and two Navilink A59
thermostats on a Heltec V3.4 (SX1262).

## What works

| Capability | Status |
|---|---|
| Heating energy | ✅ Read; matches the yearly total of the TaHoma app on the first installation, and the heat pump's own energy graph on the third (2539 kWh against about 2400) |
| Hot-water energy | ✅ Read; matches the yearly total of the TaHoma app on the first installation, and the heat pump's own energy graph on the third (1135 kWh against about 1100) |
| Total energy, cooling energy | ✅ Read; on the third installation the total grew over more than a week of heating and stayed the sum of heating, hot water and cooling, and the cooling counter stayed at 95 kWh, the figure the TaHoma's API gives. On the first installation the cooling counter read 329 kWh, and the TaHoma app shows roughly 300 kWh of cooling for 2024; the total answered without a value there. Nobody has watched the cooling counter rise yet |
| Reading alongside a TaHoma | ✅ The hub waits while the TaHoma or a room thermostat uses the heat pump's data transport |
| Outdoor temperature | ⚠️ Experimental: read between 11.4 and 14.7 °C, follows the weather; a value below zero has not been seen yet; on the second and third installation it matches the unit's screens |
| Zone temperature, heating target, hot-water target | ✅ Read; the first zone's temperature and target match its room thermostat (20.2 °C, 20.0 °C) and the hot-water target the setpoint on the unit (51 °C); on the second installation the zone's target and room temperature match the screens of the heat pump and its Navilink A59 |
| Hot-water Comfort and Eco targets | ⚠️ Experimental: read as 55 °C and 40 °C on the second installation (`0x0101`, `0x0102`), reported correct on the third; read only |
| Second zone temperature and target | ✅ Read; on the third installation both zones' temperatures and targets match the heat pump's screen and the two Navilink A59 thermostats |
| Comfort and eco temperature of a zone | ✅ Read and set in both zones under `comfort_target:`, `comfort_target_setting:`, `eco_target:` and `eco_target_setting:`; on the third installation the heat pump's screen showed all four changes after a few seconds. See [Setting the comfort and eco temperatures](#setting-the-comfort-and-eco-temperatures) |
| Running state, water temperatures | ❌ Not available: a sweep of every entry the heat pump answers found no compressor, defrost or backup-heater state and no flow, return or tank temperature |
| Other setpoints, modes, climate card | ❌ Not offered: entries the TaHoma reads, readable with the `read_object` probe but not decoded as readings |

## Configuration

The heat pump has no cover, light or climate entry, so a [`sensor:` entry](../configuration/sensor.md)
declares it. The hub needs the system key of the installation the heat pump belongs to, the one of
its TaHoma or Cozytouch.

```yaml
sensor:
  - platform: home_io_control
    name: "Heat pump"
    io_device_id: "ABC123"
    io_device_type: heat_pump
    io_subtype: 1
    heating_energy:
      name: "Heat pump heating energy"
    hot_water_energy:
      name: "Heat pump hot water energy"
    total_energy:
      name: "Heat pump total energy"
    cooling_energy:
      name: "Heat pump cooling energy"
    hot_water_target:
      name: "Hot-water target"
    hot_water_comfort_target:
      name: "Hot-water Comfort target"
    hot_water_eco_target:
      name: "Hot-water Eco target"
    # Experimental: no value below zero has been seen yet
    outdoor_temperature:
      name: "Outdoor temperature"
    zones:
      - zone: 1
        temperature:
          name: "Zone temperature"
        heating_target:
          name: "Heating target"
        comfort_target_setting:
          name: "Comfort temperature"
        eco_target_setting:
          name: "Eco temperature"
      # Only for a heat pump with two zones
      - zone: 2
        temperature:
          name: "Zone 2 temperature"
        heating_target:
          name: "Zone 2 heating target"
```

Each heating zone is an item of `zones:` with its number and its keys; values of the whole heat pump stay on the
entry. A heat pump has one or two zones. See [Units with zones](../configuration/sensor.md#units-with-zones).

`hot_water_comfort_target:` and `hot_water_eco_target:` are the saved domestic-hot-water presets, not the currently
active target. They are experimental: on a second Alfea Duo Extensa A.I. installation reported in
[issue #244](https://github.com/laberning/home_io_control/issues/244), entry `0x0101` read `80 37` (55 °C Comfort)
and `0x0102` read `80 28` (40 °C Eco), and no other installation has confirmed them. They are
read-only sensors.

`temperature:` and `heating_target:` of zone 1 show the room temperature of the first zone and the target that zone
heats to, and `hot_water_target:` on the entry the temperature hot water is heated to, in degrees. They are read at the same offsets and with the
same layout as on the boiler, from the entries `0x018A`, `0x00F1` and `0x0104`. In
[issue #244](https://github.com/laberning/home_io_control/issues/244) the room thermostats write the
room temperature to `0x018A` and `0x018B`, and `0x00F0` holds the active target of each zone; on the
boiler, `0x0189` and `0x00F0` are tables of one entry per zone, and `0x018A` and `0x00F1` are the
first zone's entries ([Atlantic Naia boiler](atlantic-boiler.md)). On the reported heat pump all three
read at the first try: `80 00 CA` for 20.2 °C right after the zone's thermostat wrote that value,
`80 00 C8` for the 20.0 °C set on the thermostat, and `80 33` for the 51 °C hot-water setpoint set on
the unit. A heating target the heat pump reports as 0.0 and a value outside 5 to 35 °C
show no state, and so does a hot-water target of 0.

`temperature:` and `heating_target:` of zone 2 show the room temperature and the target of the second
zone, in degrees, for a heat pump with two zones. They are the second entries of the same tables, at `0x018B`
and `0x00F2`, and decode like the first zone's. On the reported heat pump the entries read
`80 00 D5` (21.3 °C) at `0x018B` and `80 00 C8` (20.0 °C) at `0x00F2`, and the whole table at `0x0189`
began `80 00 BE 00 D5`, the room temperatures of the first and the second zone
([issue #244](https://github.com/laberning/home_io_control/issues/244)). On the third installation the hub's
readings of both zones' temperatures and targets match the heat pump's screen and its two Navilink A59
thermostats. Only the heat pump has a second zone; the boiler does not.

Each counter, the hot-water target and the comfort and eco temperatures are read once an hour, and the outdoor
temperature, the zone temperatures and the heating targets every 10 minutes, unless the entry sets `update_interval` (at
least 5 minutes), which then applies to all of them. A read opens the entry, reads
one block and closes it, about 2 seconds of radio traffic. The heat pump is never sent a status read.
After repeated missed reads the outdoor and zone temperatures and the heating targets show no value
rather than an old one; the counters, the hot-water target and the comfort and eco temperatures keep their last
value.

## Setting the comfort and eco temperatures

These keys stand in the `zones:` item of the zone they belong to:

| Key | Entity | What it shows or sets |
|---|---|---|
| `comfort_target` | sensor | The saved comfort temperature |
| `comfort_target_setting` | number, 5.0 to 35.0 °C, step 0.5 | Shows and sets it |
| `eco_target` | sensor | The saved eco temperature |
| `eco_target_setting` | number, 5.0 to 35.0 °C, step 0.5 | Shows and sets it |

**Whose address is needed.** The heat pump takes a write only from a controller it knows. The hub writes
under its own `node_id`, so set up the hub with the `node_id` and system key of your TaHoma, which
[Key extraction](../key-extraction.md) gives you. The heat pump on the third installation takes the
changes of a hub that was set up by key extraction from a TaHoma Switch. A hub whose `node_id` the heat pump
does not know is refused: the number goes back to the old value and the log names `BAD_MAC`.

**What has been written so far.** This hub set the comfort and eco temperatures of both zones on the third
installation. On the second one the comfort temperature of the first zone (`0x0089`)
was set from 23 to 22 °C and back with other software, under the address of the room thermostat paired with
it; the same write from an address the heat pump did not know was refused
([issue #244](https://github.com/laberning/home_io_control/issues/244),
[pull request #328](https://github.com/laberning/home_io_control/pull/328)). The second zone's comfort
temperature is at `0x008A`, and the eco temperatures are at `0x009A` and `0x009B`.

The hub sets a temperature only after it has read that zone's value since it started, about a minute after
boot. An earlier change is not sent; the log says so and the hub reads the value at once, so you can try again after
a moment. After a write it reads the saved temperature back, and the target in force when the entry has
`heating_target:`.

The room thermostats use the heat pump's data transport often, so a change waits until the transport has
been quiet for 1.5 seconds, is tried again when the heat pump answers busy, and is given up after 10
seconds with a line in the log. The number shows the new value at once and goes back when the write fails;
set `optimistic_state: false` on the entry to show only what the heat pump answered
([What a card shows after a command](../heating.md#what-a-card-shows-after-a-command)).

## How a counter is read

A TaHoma reads the heat pump's values as entries of one data object, each at its own offset. The hub
reads them the same way: an open of object `0x1001` in class `0x0C` at the entry's offset, which the
heat pump answers empty, then the same open of object `0x1002`, which gives the entry. The
heating energy is at offset `0x0023`, the hot-water energy at `0x0025`, the total at `0x0021` and the
cooling energy at `0x02D8`. The answer is a marker byte
`80` followed by the count of kWh, big-endian: `80 24 AC` is 9388 kWh. The outdoor temperature is at
offset `0x019B`: the marker byte, then signed tenths of a degree, `80 00 77` for 11.9 °C. An entry
that has no value answers `81 FF FF`. The reads are in the corpus as
`tests/corpus/captures/probe/atlantic_alfea_probe_read_object_heating_energy_sx1276.yaml` and
`tests/corpus/captures/probe/atlantic_alfea_probe_outdoor_temperature_sx1276.yaml`.

The other entries the TaHoma reads can be read with the
[`read_object` probe](../diagnostic-probes.md#reading-a-device-object) at index `30`, for example
`30:0x019F`. Apart from the ones above, nothing in them is decoded yet.

## Evidence

One Atlantic Alfea Duo Extensa A.I. with two heating zones, on an SX1276 board beside the
installation's TaHoma Switch, and one Alféa Extensa Duo A.I. 5 kW with one heating zone and a
Navilink A59 thermostat, on a Heltec V3 (SX1262), and one Alfea Extensa Duo A.I. with two zones and two Navilink A59
thermostats, on a Heltec V3.4 (SX1262) with its key extracted from a TaHoma Switch
([issue #244](https://github.com/laberning/home_io_control/issues/244)). The corpus captures, all
from the first installation, are named in the section before this one.

## See also

- [Sensor-only devices](../configuration/sensor.md)
- [Atlantic Naia boiler](atlantic-boiler.md)
- [Supported devices](../supported-devices.md)
