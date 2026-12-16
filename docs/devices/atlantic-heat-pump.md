# Atlantic Alfea heat pump
<!-- doxygen-label: dev_atlantic_heat_pump -->

An air-to-water heat pump sold by Atlantic, with heating zones and a hot-water tank, that a TaHoma
Switch or a Cozytouch reads over IO-Homecontrol (node type `0x16`, subtype 1). The hub reads its two
energy counters, the heating energy and the hot-water energy, in whole kilowatt-hours, and the
first zone's temperature and target, the hot-water target and, experimentally, the outdoor
temperature its sensor measures, the saved hot-water Comfort and Eco targets and the second zone's
temperature and target. It writes nothing to the heat pump: no setpoint, no mode, no hot-water
preset. Two installations are reported
([issue #244](https://github.com/laberning/home_io_control/issues/244)): an Atlantic Alfea Duo
Extensa A.I. with two heating zones on an SX1276 board, and an Alféa Extensa Duo A.I. 5 kW with one
heating zone on a Heltec V3 (SX1262).

## What works

| Capability | Status |
|---|---|
| Heating energy | ✅ Read; matches the yearly total of the TaHoma app |
| Hot-water energy | ✅ Read; matches the yearly total of the TaHoma app |
| Reading alongside a TaHoma | ✅ The hub waits while the TaHoma or a room thermostat uses the heat pump's data transport |
| Outdoor temperature | ⚠️ Experimental: read between 11.4 and 14.7 °C, follows the weather; a value below zero has not been seen yet; on the second installation it matches the unit's screens |
| Zone temperature, heating target, hot-water target | ✅ Read; the first zone's temperature and target match its room thermostat (20.2 °C, 20.0 °C) and the hot-water target the setpoint on the unit (51 °C); on the second installation the zone's target and room temperature match the screens of the heat pump and its Navilink A59 |
| Hot-water Comfort and Eco targets | ⚠️ Experimental: read as 55 °C and 40 °C on the second installation (`0x0101`, `0x0102`); read only |
| Second zone temperature and target | ⚠️ Experimental: read once on the first installation (21.3 °C, 20.0 °C), not yet as the hub's readings; match them against the second zone's room thermostat |
| Running state, water temperatures | ❌ Not available: a sweep of every entry the heat pump answers found no compressor, defrost or backup-heater state and no flow, return or tank temperature |
| Other setpoints, modes | ❌ Not offered: entries the TaHoma reads, readable with the `read_object` probe but not decoded as readings |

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
    zone_temperature:
      name: "Zone temperature"
    heating_target:
      name: "Heating target"
    hot_water_target:
      name: "Hot-water target"
    hot_water_comfort_target:
      name: "Hot-water Comfort target"
    hot_water_eco_target:
      name: "Hot-water Eco target"
    # Experimental: no value below zero has been seen yet
    outdoor_temperature:
      name: "Outdoor temperature"
    # Experimental: for a heat pump with two zones; not yet read through the hub
    zone_2_temperature:
      name: "Zone 2 temperature"
    zone_2_heating_target:
      name: "Zone 2 heating target"
```

`hot_water_comfort_target:` and `hot_water_eco_target:` are the saved domestic-hot-water presets, not the currently
active target. They are experimental: on a second Alfea Duo Extensa A.I. installation reported in
[issue #244](https://github.com/laberning/home_io_control/issues/244), entry `0x0101` read `80 37` (55 °C Comfort)
and `0x0102` read `80 28` (40 °C Eco), and no other installation has confirmed them. They are
read-only sensors.

`zone_temperature:`, `heating_target:` and `hot_water_target:` show the room temperature of the first zone, the target that zone heats to
and the temperature hot water is heated to, in degrees. They are read at the same offsets and with the
same layout as on the boiler, from the entries `0x018A`, `0x00F1` and `0x0104`. In
[issue #244](https://github.com/laberning/home_io_control/issues/244) the room thermostats write the
room temperature to `0x018A` and `0x018B`, and `0x00F0` holds the active target of each zone; on the
boiler, `0x0189` and `0x00F0` are tables of one entry per zone, and `0x018A` and `0x00F1` are the
first zone's entries ([Atlantic Naia boiler](atlantic-boiler.md)). On the reported heat pump all three
read at the first try: `80 00 CA` for 20.2 °C right after the zone's thermostat wrote that value,
`80 00 C8` for the 20.0 °C set on the thermostat, and `80 33` for the 51 °C hot-water setpoint set on
the unit. A heating target the heat pump reports as 0.0 and a value outside 5 to 35 °C
show no state, and so does a hot-water target of 0.

`zone_2_temperature:` and `zone_2_heating_target:` show the room temperature and the target of the second
zone, in degrees, for a heat pump with two zones. They are the second entries of the same tables, at `0x018B`
and `0x00F2`, and decode like the first zone's. On the reported heat pump the entries read
`80 00 D5` (21.3 °C) at `0x018B` and `80 00 C8` (20.0 °C) at `0x00F2`, and the whole table at `0x0189`
began `80 00 BE 00 D5`, the room temperatures of the first and the second zone
([issue #244](https://github.com/laberning/home_io_control/issues/244)). Until a read through the hub
is checked against the second zone's room thermostat the two keys are experimental. Only the heat pump
has these keys; the boiler does not.

Each counter and the hot-water target are read once an hour, and the outdoor temperature, the zone
temperatures and the heating targets every 10 minutes, unless the entry sets `update_interval` (at
least 5 minutes), which then applies to all of them. A read opens the entry, reads
one block and closes it, about 2 seconds of radio traffic. The heat pump is never sent a status read.
After repeated missed reads the outdoor and zone temperatures and the heating targets show no value
rather than an old one; the counters and the hot-water target keep their last value.

## How a counter is read

A TaHoma reads the heat pump's values as entries of one data object, each at its own offset. The hub
reads them the same way: an open of object `0x1001` in class `0x0C` at the entry's offset, which the
heat pump answers empty, then the same open of object `0x1002`, which gives the entry. The
heating energy is at offset `0x0023` and the hot-water energy at `0x0025`. The answer is a marker byte
`80` followed by the count of kWh, big-endian: `80 24 AC` is 9388 kWh. The outdoor temperature is at
offset `0x019B`: the marker byte, then signed tenths of a degree, `80 00 77` for 11.9 °C. An entry
that has no value answers `81 FF FF`. The reads are in the corpus as
`tests/corpus/captures/probe/atlantic_alfea_probe_read_object_heating_energy_sx1276.yaml` and
`tests/corpus/captures/probe/atlantic_alfea_probe_outdoor_temperature_sx1276.yaml`.

The other entries the TaHoma reads can be read with the
[`read_object` probe](../diagnostic-probes.md#reading-a-device-object) at index `30`, for example
`30:0x02D8`. Apart from the ones above, nothing in them is decoded yet.

## Evidence

One Atlantic Alfea Duo Extensa A.I. with two heating zones, on an SX1276 board beside the
installation's TaHoma Switch, and one Alféa Extensa Duo A.I. 5 kW with one heating zone and a
Navilink A59 thermostat, on a Heltec V3 (SX1262)
([issue #244](https://github.com/laberning/home_io_control/issues/244)). The corpus captures, all
from the first installation, are named in the section before this one.

## See also

- [Sensor-only devices](../configuration/sensor.md)
- [Atlantic Naia boiler](atlantic-boiler.md)
- [Supported devices](../supported-devices.md)
