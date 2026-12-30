# Atlantic Naia gas boiler
<!-- doxygen-label: dev_atlantic_boiler -->

A gas boiler sold by Atlantic, with a heating zone and instantaneous hot water, that a TaHoma Switch
and a Navilink room thermostat drive over IO-Homecontrol (node type `0x16`, subtype 2). The hub
reads the temperature of its zone, the target that zone is heating to, the comfort and eco targets
it is set to, the temperature it heats hot water to, its three gas consumption counters, the period
its zone heats in and its error code, and it sets the heating mode, the comfort and eco targets, the
two hot-water targets and the hot-water mode, switches heating, hot water and its boost on and off, and
starts and ends an override of its zone's target, from Home Assistant, where a climate card shows the zone. The reads and the writes are confirmed on one Atlantic Naia with one zone in use, on an
SX1276 board ([issue #281](https://github.com/laberning/home_io_control/issues/281)).

## What works

| Capability | Status |
|---|---|
| Zone temperature | ✅ Read as 18.4 °C, the entry the room thermostat publishes its ambient temperature into |
| Heating target | ✅ Read as the target of the period the appliance's schedule is in, 17.0 °C in eco and 20.0 in comfort. While heating is stopped the boiler reports 0.0, which shows as no value |
| Comfort and eco targets | ✅ Read as 20.0 and 17.0 °C, the two values the installation is set to |
| Hot-water target | ✅ Read as 65 °C, the value the vendor app reports. `0x0104` is the target in force and refuses a write; the comfort and eco settings behind it are `0x0101` and `0x0102`. While hot water is stopped the boiler reports 0, which shows as no value |
| Gas consumption counters | ✅ Total, heating and hot-water counters read in whole kWh (`0x0022`, `0x0024`, `0x0026`) with 2.5 s between the two opens |
| Heating period | ✅ Read as the period that the zone heats in now: `80 01` comfort, `80 02` eco and `80 00` while heating is stopped. `80 07` is a derogation, a temporary target set on the room thermostat or in the vendor app, which the vendor's cloud reported on this boiler |
| Error code | ✅ Read as 0, `80 00 00`, while the boiler reports no error. No other code has been seen |
| Reading alongside a TaHoma | ✅ The hub waits while the TaHoma or the room thermostat uses the boiler's data transport |
| Heating mode | ✅ A select of comfort, eco, scheduling and stop, written to the first zone. Scheduling to comfort, eco or stop and back was written from the hub and read back, and the select showed the new mode within about 10 seconds |
| Comfort and eco targets | ✅ Numbers from 5.0 to 35.0 °C in steps of 0.5, written to the first zone. Comfort 20.0 to 20.5 and back and eco 17.0 to 17.5 and back were written from the hub and read back |
| Hot-water comfort and eco targets | ✅ Read as sensors under `hot_water_comfort_target:` and `hot_water_eco_target:`, and written by numbers from 30 to 65 °C in whole degrees under `hot_water_comfort_target_setting:` and `hot_water_eco_target_setting:`. Comfort 60 to 58 and back and eco 55 to 54 and back were written from the hub and read back; the hub reads them as 60 and 55 °C, the installation's settings |
| Hot-water mode | ✅ A select of comfort, eco, scheduling and stop. Each was written from the hub and read back, and scheduling restored. Stop turns hot water off, and the target in force then shows no value |
| Hot water on and off | ✅ A switch. Off sets the hot-water mode to stop, and on brings back the mode it had. Both were written from the hub and read back |
| Hot-water boost | ✅ A switch, written on and off from the hub and read back. The target in force stayed at 60 °C during the boost. While hot water is off the boost entry answers no value and the switch keeps its state, and a boost that was on is on again when hot water comes back |
| Heating on and off | ✅ A switch for the first zone. Off sets the heating mode to stop, and on brings back the mode it had. Both were written from the hub and read back. The heating mode's stop and its other modes turn heating off and on too |
| Override | ✅ A number for the override target, a switch that starts and ends the override of the first zone and a number for its length, which the hub keeps. 18.5 °C was started from the hub during the schedule's eco period and the heating target read 18.5, the period `derogation`. Off brought back the eco target ([Overriding the target](#overriding-the-target)) |
| Climate card | ✅ A thermostat card of the first zone built on the readings above ([The climate card](#the-climate-card)). Auto, heat, off and targets in scheduling and eco were set from the card and read back |
| Zone 2 and up | ❌ Not read or written: the hub reads and writes the first zone only |

## Configuration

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
    hot_water_target:
      name: "Boiler hot water target"
    hot_water_comfort_target:
      name: "Boiler hot water comfort target"
    hot_water_eco_target:
      name: "Boiler hot water eco target"
    gas_total_energy:
      name: "Boiler gas total energy"
    gas_heating_energy:
      name: "Boiler gas heating energy"
    gas_hot_water_energy:
      name: "Boiler gas hot water energy"
    error_code:
      name: "Boiler error code"
    zones:
      - zone: 1
        temperature:
          name: "Living room temperature"
        heating_target:
          name: "Boiler heating target"
        comfort_target:
          name: "Boiler comfort target"
        eco_target:
          name: "Boiler eco target"
        heating_period:
          name: "Boiler heating period"
        override_time_left:
          name: "Boiler override time left"
```

The keys of the heating zone stand in the item of `zones:` for zone 1, the only zone the hub reads on a boiler; hot
water, gas consumption and the error code belong to the whole boiler and stay on the entry. See
[Units with zones](../configuration/sensor.md#units-with-zones).

## Setting the mode and the targets

More keys of the same entry build the entities that write the boiler. Each shows what the boiler
last reported for its entry, so it can be used without a sensor that shows the same value. Write the keys of the
first zone inside its `zones:` item and the hot-water keys on the entry:

| Key | Entity | Writes |
|---|---|---|
| `heating_mode` | select: `comfort`, `eco`, `scheduling`, `stop`, and `other` that is shown only | The heating mode of the first zone |
| `comfort_target_setting` | number, 5.0 to 35.0 °C, step 0.5 | The comfort target |
| `eco_target_setting` | number, 5.0 to 35.0 °C, step 0.5 | The eco target |
| `hot_water_comfort_target_setting` | number, 30 to 65 °C | The temperature hot water is heated to in comfort |
| `hot_water_eco_target_setting` | number, 30 to 65 °C | The temperature hot water is heated to in eco |
| `hot_water_mode` | select: `comfort`, `scheduling`, `stop`, `eco`, and `other` that is shown only | The hot-water mode |
| `hot_water` | switch | Hot water on or off. Off is the hot-water mode stop |
| `hot_water_boost` | switch | The hot-water boost |
| `heating` | switch | Heating of the first zone on or off. Off is the heating mode stop |
| `override_target` | number, 5.0 to 35.0 °C, step 0.5 | The target of an override of the first zone |
| `override` | switch | An override of the first zone, on or off |
| `override_duration` | number, 1 to 24 hours | The length of the next override, a setting the hub keeps |

```yaml
sensor:
  - platform: home_io_control
    name: "Boiler"
    io_device_id: "ABC123"
    io_device_type: heat_pump
    io_subtype: 2
    hot_water_comfort_target_setting:
      name: "Boiler hot water comfort target setting"
    hot_water:
      name: "Boiler hot water"
    zones:
      - zone: 1
        heating_mode:
          name: "Boiler heating mode"
        comfort_target_setting:
          name: "Boiler comfort target setting"
```

A write is a short data-transport session: an open of the entry (command `0x48`), one block that
carries the value, and a close, about 2 seconds of radio traffic. The boiler asks for no
authentication, so the declaration in YAML is the only guard: the hub writes only to a device you
declare. The hub checks the range before it sends anything, so a value outside it is refused and never
clamped; the boiler itself ignores such a value without an error. The hub writes `comfort_target_setting` and
`eco_target_setting` only after it has read that value since it started, about a minute after boot. An earlier
change is not sent; the log says so and the hub reads the value at once, so you can try again after a moment.

After a write the hub reads the entry back, and after a comfort or eco target also the target in force when the
entry has `heating_target:`. The entity shows the value you set at once and what the boiler answered after that, so
it goes back to the old value when the boiler did not take the write; see
[What a card shows after a command](../heating.md#what-a-card-shows-after-a-command). The first read of an entry
after a write answers one byte instead of its value, so the hub reads the entry again after that byte. The
byte was `40` after every write the boiler took and `59` after the one it ignored, a hot-water target of 70
°C; it looks like the status of the write.

A write waits for the boiler's data transport, which the room thermostat uses every 105 seconds to write
the zone temperature. The write waits in the queue until no other controller was heard for 1.5 seconds
and the hub's own read of the boiler is over. After 10 seconds of waiting it is given up with one log
line ([ADR 0178](../adr/0178-a-command-to-a-unit-with-busy-thermostats-waits-in-the-queue-and-is-tried-again.md)).
A heating mode the hub has no option for (a manual or external-scheduling mode, for
instance) shows as `other` in the select, and the log names the value. Choosing `other` writes nothing
and is refused with one log line. The hot-water target in force
(`hot_water_target`) cannot be written: the boiler refuses a write of it, so the comfort and eco
targets behind it are the settings.

The captured write of the mode is `48 01 0C 00 10 01 00 2F 00 01`, answered `49 7C 00 00 01`; then
`4A 7C 00 01 01` for comfort, answered `4B 7C 00 01`; then `4A 7C 00 00`, answered `4B 7C 00 00`.
The value goes without the marker byte a read answers with, as one byte for the two modes, the hot-water
targets and the three switches (`00` or `01`), as two bytes of signed tenths, high byte first, for
the comfort, eco and override targets, and as `00 01` or `00 00` for the override. A zone `n` keeps its entries `n - 1` places after the first zone's; the
hub writes the first zone only. The hub's write of stop and its read-back are in the corpus as
`tests/corpus/captures/exchange/atlantic_naia_exchange_write_heating_mode_sx1276.yaml`.

The zone temperature, the heating target, the heating mode, the heating period, heating on or off,
the error code, the hot-water boost, the override and its time left are read every 10 minutes, the comfort, eco
and override targets, the three hot-water targets, the hot-water mode, hot water on or off and the three gas consumption
counters once an hour, unless the entry sets `update_interval` (at least 5 minutes), which then
applies to every reading of the entry. A read opens the entry, reads one block and closes it, about
2 seconds of radio traffic. A gas counter read waits 2.5 s between its two opens, about 4 seconds in
all. The boiler is never sent a status read. After repeated missed reads the zone temperature, the
heating target, the error code and the override's time left show no value rather than an old one, and the two modes, the
heating period, the targets, the four switches and the gas counters keep their last value.

### Overriding the target

An override is a target for the first zone that holds for a number of hours, whatever the schedule or
the mode says. The room thermostat starts one for 24 hours when its setpoint is changed. While it runs,
the heating target is the override's and the heating period reads `derogation`. A new override target
applies at once, and a change of the heating mode leaves the override running, except stop: after stop
and back to comfort the override had ended. It also ends when it is switched off or its time is up, and the
target of the schedule or the mode comes back. After a write of the mode or of heating on or off, the hub
reads the override and its time left again. The `override_time_left` key
shows the minutes left (`0x012C`, `80 00 00 00 3C` is 60), 0 while no override runs. While heating is stopped,
the boiler acknowledges a start and runs no override, so the switch reads back off.

The boiler takes the length of an override (`0x011B`, in hours) when the override starts, and answers a
read of it with one byte and no value. A length written during an override applies to the next one. So
`override_duration` is a setting the hub keeps
([ADR 0173](../adr/0173-a-boilers-override-length-is-a-setting-the-hub-keeps-and-writes-before-the-start.md)):
it shows the hours you set, has no value until you set one, and keeps them across reboots and firmware
updates. Before each start, from the switch or the climate card, the hub writes that length, and the
start is not sent when the boiler does not take it. Without a set length an override lasts the length
the boiler last took, 24 hours after the room thermostat started one. The
on/off entry `0x02DD` holds one bit per zone, and the hub writes it whole (`00 01` or `00 00`), which
would also end another zone's override. So the hub reads the number of zones (`0x0007`, `80 01` here)
once a day and refuses the switch, with a log line, on a boiler that reports more than one. Before that
read, about a minute after boot, the switch is not refused. The hub's start is in the corpus as
`tests/corpus/captures/exchange/atlantic_naia_exchange_write_override_sx1276.yaml`, the length and the
start written one after the other as
`tests/corpus/captures/exchange/atlantic_naia_exchange_write_override_length_sx1276.yaml`, the reads of the
two entries as `tests/corpus/captures/probe/atlantic_naia_probe_read_object_override_sx1276.yaml` and the
read of the zone count as `tests/corpus/captures/probe/atlantic_naia_probe_read_object_zone_count_sx1276.yaml`.

## The climate card

The `climate:` key of a zone builds a thermostat card for it
([ADR 0172](../adr/0172-a-boilers-climate-card-is-built-on-its-readings-and-a-target-is-an-override.md)). It needs no
other key: the hub reads the zone temperature, the heating target and the heating mode for it.

```yaml
sensor:
  - platform: home_io_control
    name: "Boiler"
    io_device_id: "ABC123"
    io_device_type: heat_pump
    io_subtype: 2
    zones:
      - zone: 1
        climate:
          name: "Living room"
```

The card shows the zone temperature as its current temperature and the heating target in force as its
target. Its mode is off for the heating mode stop, heat for comfort and eco, and auto for scheduling, and
choosing one writes stop, comfort or scheduling. A mode the hub does not write shows too: manual as heat,
external scheduling and auto as auto, absence as off; this rests on the boiler owner's table in
[issue #281](https://github.com/laberning/home_io_control/issues/281) and has not been seen on a card yet.

A target set on the card starts an override
([Overriding the target](#overriding-the-target)), so it never changes the comfort and eco targets. The hub
sends the start only after the boiler acknowledged the target. While heating is stopped the boiler runs no
override, so a target then changes nothing. The card cannot end an override: turn off the `override:`
switch for that. The card shows a mode and a target you set at once and takes back what was not written; what
the boiler reports replaces them when the read-backs arrive, about 10 seconds later.

## How a reading is read

The boiler keeps its values in the same data object a heat pump does, and the hub reads an entry the
way a TaHoma does: an open of object `0x1001` in class `0x0C` at the entry's offset, which the boiler
answers empty, then the same open of object `0x1002`, which gives the entry. The answer is a marker
byte `80` and then the value: signed tenths of a degree for the four heating temperatures
(`80 00 B8` is 18.4 °C), one whole degree for the hot-water target (`80 41` is 65 °C). The heating
mode and the two hot-water settings are read in the same marker-and-byte form (`80 07` is stop, `80 3C`
is 60 °C).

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
| Zone count | `0x0007` | none: it is not per zone |
| Gas total energy | `0x0022` | none: whole-boiler counter (`80 <u16>` in kWh) |
| Gas heating energy | `0x0024` | none: whole-boiler counter (`80 <u16>` in kWh) |
| Gas hot-water energy | `0x0026` | none: whole-boiler counter (`80 <u16>` in kWh) |
| Heating mode | `0x002F` | `0x002E` |
| Hot-water mode | `0x005C` | none: it is not per zone |
| Heating period | `0x0063` | `0x0062` |
| Comfort target | `0x0089` | `0x0088` |
| Eco target | `0x009A` | `0x0099` |
| Heating target | `0x00F1` | `0x00F0` |
| Hot-water comfort target | `0x0101` | none: it is not per zone |
| Hot-water eco target | `0x0102` | none: it is not per zone |
| Hot-water target | `0x0104` | none: it is not per zone |
| Override target | `0x010A` | `0x0109`, not read |
| Override time left | `0x012C` | `0x012B`, four bytes per zone |
| Hot-water boost | `0x013D` | none: it is not per zone |
| Zone temperature | `0x018A` | `0x0189` |
| Heating on or off | `0x01BC` | `0x01BB` |
| Hot water on or off | `0x01DD` | none: it is not per zone |
| Error code | `0x02DA` | none: it is not per zone |
| Override on or off | `0x02DD` | none: one bit per zone |

An entry the appliance has nothing for answers one byte, which is not a value: offsets no controller
opens here answer a single `95`, and so does `0x019B`, the heat pump's outdoor temperature, because
`0x019A` reports no outside sensor on this appliance. A temperature entry
read within 400 ms of its prepare open answers a length of `0xFFFF`, which the 650 ms between a
transfer's requests already avoids. A gas counter is slower: the prepare open is what makes the
appliance fetch the value, which is ready about two seconds later and stays available about eleven,
so a data open at 650 to 1500 ms answers `81 FF FF` and a read 2.5 s after the prepare open answers
the counter in whole kWh (`80 0C 86` is 3206 kWh). A count has 16 bits, so it reaches at most 65,535
kWh; what the boiler reports beyond that has not been seen. The three counter readings use a recipe
row of their own that waits 2.5 s between the two opens. One read in 362 answered a count nine below
the true one, with its low nibble zeroed, and the next read answered the true count again. The reads are
in the corpus as
`tests/corpus/captures/probe/atlantic_naia_probe_read_object_readings_sx1276.yaml`,
`tests/corpus/captures/probe/atlantic_naia_probe_read_object_targets_and_mode_sx1276.yaml` and
`tests/corpus/captures/probe/atlantic_naia_probe_read_object_gas_energy_sx1276.yaml`.

The [`read_object` probe](../diagnostic-probes.md#reading-a-device-object) reads the other offsets
above at index `31` and the three gas counter offsets (`0x0022`, `0x0024`, `0x0026`) at index `32`.
Index `30` reads the offsets this appliance shares with the heat pump, up to one block (18 bytes),
among them the heating mode table (`0x002E`), the heating profile table (`0x0062`) and the heating on/off
table (`0x01BB`).

## What the hub does not use yet

The entries below were found while the boiler support was built, and no reading or setting uses them yet.
They are here for whoever adds one, and they rest on what the boiler's owner found on this one boiler. "Read by
the hub" means the owner's hub read it, "seen" means the owner saw it in the radio traffic of the TaHoma or the
room thermostat, and "reported" means it comes from the owner's posts in
[issue #281](https://github.com/laberning/home_io_control/issues/281). Of the values below, the corpus holds
the zone count, the zone names (`tests/corpus/captures/probe/atlantic_naia_probe_read_object_zone_names_sx1276.yaml`)
and the two powers (`tests/corpus/captures/probe/atlantic_naia_probe_read_object_powers_sx1276.yaml`). The owner
also shared the frames of [an absence set and cleared](https://github.com/user-attachments/files/36487772/naia-absence-writes-2026-11-14.txt)
and of [weekly program 1](https://github.com/user-attachments/files/36487780/naia-weekly-program-2026-11.txt).
Capture any other entry before you build on it. The `read_object` probe refuses some of these entries, and it
reads at most 18 bytes of one.

| Feature | Entries | What is known |
|---|---|---|
| Zones 2 to 16 | Each zone's entry sits `n - 1` places after zone 1's (`0x0030` is zone 2's heating mode). `0x02DD` has a bit per zone. `0x0007` is the number of zones. `0x01A6` holds the sixteen zone names, 12 ASCII bytes each, and `0x01A7` and `0x01A8` the first two alone | The number of zones and the names, "Zone 1" to "Zone 16", read by the hub. The rest is reported, and nothing is written: this boiler has one zone. The override is refused on a boiler that reports more than one |
| Absence | `0x0172` the target (signed tenths, high byte first). `0x0176` the start and `0x0177` the end, 6 bytes each: hour, minute, day, month, year high and low byte. `ff` six times in both ends it. `0x0175` the time left | Seen, from the vendor app through the TaHoma: start and end each written in one block, then cleared. Not written by the hub |
| Weekly programs | `0x013F` to `0x0142`, programs 1 to 4: 7 days from Monday, 3 slots a day, each slot a start and an end in minutes after midnight (2 bytes, high byte first), `ff ff ff ff` for a slot that is off. `0x0144` is the program in use, 1 to 4 | Program 1 read by the hub: `80` and 84 bytes, `01 68 05 28` (06:00 to 22:00) then two slots off, every day. Seen: a write of its 84 bytes in five blocks, the one with Monday first, which the hub's single-block write does not send yet |
| Other heating modes | `0x002F` 0 manual, 4 external scheduling, 5 auto, 6 absence | Reported. Shown by the climate card, never written |
| Other hot-water modes | `0x005C` 0 manual, 2 peak and off-peak times, 4 external scheduling, 5 peak and off-peak scheduling | Reported. Shown as `other` in the select, never written |
| Operating mode | `0x0027`, where 1 is heating. No other value has been seen | Read by the hub: `80 01` |
| Target limits | `0x0086` the lowest and `0x0087` the highest comfort and eco target | Read by the hub: `80 00 32` (5.0) and `80 01 5E` (35.0). The hub uses these two values as fixed bounds |
| Appliance facts | `0x0001` the product model (`80` and 20 ASCII bytes), `0x001D` and `0x001F` the heating and hot-water power, `0x019A` whether an outdoor sensor is fitted (`80 00`: none here) | Read by the hub. The powers read 26 and 36, the numbers the vendor's cloud shows for this boiler; they were not compared with its plate, so the unit is not confirmed |

## Evidence

One Atlantic Naia with one zone in use, on an SX1276 board beside the installation's TaHoma Switch
([issue #281](https://github.com/laberning/home_io_control/issues/281)). The corpus captures are named in the sections above.

## See also

- [Sensor-only devices](../configuration/sensor.md)
- [Atlantic Alfea heat pump](atlantic-heat-pump.md): the appliance it shares its reads with
- [Supported devices](../supported-devices.md)
