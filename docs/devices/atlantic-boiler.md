# Atlantic Naia gas boiler
<!-- doxygen-label: dev_atlantic_boiler -->

A gas boiler sold by Atlantic, with a heating zone and instantaneous hot water, that a TaHoma Switch
and a Navilink room thermostat drive over io-homecontrol (node type `0x16`, subtype 2). The hub
reads the temperature of its zone, the target that zone is heating to, the comfort and eco targets
it is set to and the temperature it heats hot water to. It writes nothing to the boiler: no target,
no mode. One Atlantic Naia with one zone in use is confirmed on an SX1276 board
([issue #281](https://github.com/laberning/home_io_control/issues/281)).

## What works

| Capability | Status |
|---|---|
| Zone temperature | ✅ Read as 18.4 °C, the entry the room thermostat publishes its ambient temperature into |
| Heating target | ✅ Read as the target of the period the appliance's schedule is in, 17.0 °C in eco, 20.0 in comfort and 0.0 when heating is stopped |
| Comfort and eco targets | ✅ Read as 20.0 and 17.0 °C, the two values the installation is set to |
| Hot-water target | ✅ Read as 65 °C, the value the vendor app reports. `0x0104` is the target in force and refuses a write; the comfort and eco settings behind it are `0x0101` and `0x0102` |
| Reading alongside a TaHoma | ✅ The hub waits while the TaHoma or the room thermostat uses the boiler's data transport |
| Modes, derogation, gas counters | ❌ Not offered: entries that decode but are not readings yet |
| Targets, modes, on/off | ❌ Not written: the boiler takes writes, which this component does not send |

## Declaring it

The boiler has no cover, light or climate entry, so a
[`sensor:` entry](../configuration/sensor.md) declares it. It needs no `system_key:` of its own: the
boiler challenges nothing in a read, so the hub reads it under whatever key it carries.

```yaml
sensor:
  - platform: home_io_control
    name: "Boiler"
    io_device_id: "ABC123"
    io_device_type: heat_pump
    io_subtype: 2
    zone_temperature:
      name: "Living room temperature"
    heating_target:
      name: "Boiler heating target"
    comfort_target:
      name: "Boiler comfort target"
    eco_target:
      name: "Boiler eco target"
    hot_water_target:
      name: "Boiler hot water target"
```

The zone temperature and the heating target are read every 10 minutes, the three targets the boiler
is set to once an hour, unless the entry sets `update_interval` (at least 5 minutes), which then
applies to all five. A read opens the entry, reads one block and closes it, about 2 seconds of radio
traffic. The boiler is never sent a status read. After repeated missed reads the zone temperature and
the heating target show no value rather than an old one; the three targets keep their last value.

## How a reading is read

The boiler keeps its values in the same data object a heat pump does, and the hub reads an entry the
way a TaHoma does: an open of object `0x1001` in class `0x0C` at the entry's offset, which the boiler
answers empty, then the same open of object `0x1002`, which gives the entry. The answer is a marker
byte `80` and then the value: signed tenths of a degree for the four heating temperatures
(`80 00 B8` is 18.4 °C), one whole degree for the hot-water target (`80 41` is 65 °C).

An offset of this appliance holds either a table of up to 16 entries, one per zone, or one entry of
the table before it. The 33 bytes of `0x0189` are the zone temperature table and the 3 bytes of
`0x018A` its first entry, the same value; a write of a zone's value goes to the entry's offset, which
is how the room thermostat publishes its ambient temperature. The readings read the entry of the first
zone, so each is 2 or 3 bytes. A table is 16 entries wide whatever the installation: this appliance
declares one zone in `0x0007` and sets only the first entry of the capability table `0x0008`, so the
entries after it are unconfigured slots. Entry 2 answers a default where a setting has one and
nothing for a temperature, and entries 3 to 16 read absent:

| Reading | Offset | Table |
|---|---|---|
| Comfort target | `0x0089` | `0x0088` |
| Eco target | `0x009A` | `0x0099` |
| Heating target | `0x00F1` | `0x00F0` |
| Hot-water target | `0x0104` | none: it is not per zone |
| Zone temperature | `0x018A` | `0x0189` |

An entry the appliance has nothing for answers one byte, which is not a value: offsets no controller
opens here answer a single `95`, and so does `0x019B`, the heat pump's outdoor temperature, because
`0x019A` reports no outside sensor on this appliance. An entry
read within 400 ms of its prepare open answers a length of `0xFFFF`, which the 650 ms between a
transfer's requests already avoids. The reads are in the corpus as
`tests/corpus/captures/probe/atlantic_naia_probe_read_object_readings_sx1276.yaml`.

The [`read_object` probe](../diagnostic-probes.md#reading-a-device-object) reads the five offsets
above at index `31`. Index `30` reads the offsets this appliance shares with the heat pump, up to
one block (18 bytes), among them the heating mode table (`0x002E`), the heating profile table
(`0x0062`), the hot-water mode (`0x005C`), heating and hot water on/off (`0x01BB`, `0x01DD`) and the
error state (`0x02DA`). The single-zone entries missing from the heat pump's offset list (`0x002F`,
`0x0063`, `0x01BC`) and the gas counters (`0x0022`, `0x0024`, `0x0026`) are in neither allowlist
yet. A gas counter is also slower than the other offsets: the prepare open is what makes the
appliance fetch the value, which is ready about two seconds later and stays available about eleven,
so a data open at 650 ms answers a `0x81` marker and `FF FF` and a read about two seconds after the
prepare open answers the value, whole kWh in two bytes.
