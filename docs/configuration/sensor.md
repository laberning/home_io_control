# Sensor-only devices
<!-- doxygen-label: cfg_sensor -->

A device with nothing to switch or set, such as a heat pump that only keeps energy counters, is
declared with a `sensor:` entry. The entry registers the device with the hub and reads the values
you list on a schedule; each value shows as a sensor of that device.

**Status:** partial on the two kinds that offer readings, an Atlantic heat pump and an Atlantic
boiler. Each device page marks the readings that hardware has not confirmed as experimental.

```yaml
sensor:
  - platform: home_io_control
    name: "Heat pump"
    io_device_id: "ABC123"
    io_device_type: heat_pump  # a kind that offers reading keys
    io_subtype: 1
    update_interval: 1h  # optional; every reading has a default of its own, at least 5 min
    heating_energy:
      name: "Heat pump heating energy"
    hot_water_energy:
      name: "Heat pump hot water energy"
```

The entry's own sensor has no state and is not shown. Its `name` names the device: the companion
diagnostic sensors are named after it, and a reading key needs a `name` of its own.

## Configuration variables:

- `io_device_id` (**Required**): The device's node ID, 6 hexadecimal characters. A device is declared
  by one entry only; a second entry on any device platform with the same `io_device_id` is a config error
  that names both entries (see [the configuration reference](index.md)).
- `io_device_type` (**Required** for a reading key): The kind of the device. A reading key is accepted
  only on a kind that has the capability the reading needs, and the error names the kind to declare.
- `update_interval` (Optional): How often the device's readings are read. The minimum is 5 minutes:
  a read opens an object, asks for it block by block and closes it, with a pause of about 650 ms
  between requests (2.5 s between the two opens of an Atlantic boiler's gas counter), and the device
  also serves other controllers. Without the key every reading is
  read at its own default.
- The reading keys of the device's kind. Each takes every
  [sensor](https://esphome.io/components/sensor/) option, and its unit, device class and state class
  are set for you.

The keys every entity shares, such as `name`, `io_subtype`, `io_model`, `low_power` and `system_key`, are in
[Options every entity shares](index.md#options-every-entity-shares).

## Supported device types

Which readings a kind offers is part of the device's support, and the device's page lists them.

| Device | Declare | Readings |
|---|---|---|
| [Atlantic Alfea heat pump](../devices/atlantic-heat-pump.md) | `io_device_type: heat_pump`, `io_subtype: 1` | `heating_energy:` and `hot_water_energy:` (kWh), `zone_temperature:`, `heating_target:`, `hot_water_target:`, `zone_2_temperature:`, `zone_2_heating_target:`; experimental: `total_energy:` and `cooling_energy:` (kWh), `hot_water_comfort_target:`, `hot_water_eco_target:`, `outdoor_temperature:` |
| [Atlantic Naia boiler](../devices/atlantic-boiler.md) | `io_device_type: heat_pump`, `io_subtype: 2` | `zone_temperature:`, `heating_target:`, `hot_water_target:`, `hot_water_comfort_target:`, `hot_water_eco_target:`, `comfort_target:`, `eco_target:`, `gas_total_energy:`, `gas_heating_energy:`, `gas_hot_water_energy:` (kWh), `heating_period:`, `error_code:`, `override_time_left:` |

The boiler also takes keys that build the selects, numbers and switches that write its settings:
`heating_mode:`, `comfort_target_setting:`, `eco_target_setting:`, `hot_water_comfort_target_setting:`,
`hot_water_eco_target_setting:`, `hot_water_mode:`, `hot_water:`, `hot_water_boost:`, `heating:`,
`override_target:`, `override:` and `override_duration:`. See
[Setting the mode and the targets](../devices/atlantic-boiler.md#setting-the-mode-and-the-targets). Its
`climate:` key builds a thermostat card of its zone
([The climate card](../devices/atlantic-boiler.md#the-climate-card)).

A contributor adds a reading as described in
[Adding a device reading](../contributing.md#adding-a-device-reading).

## Entities this creates

One sensor for each reading key, and the
[companion diagnostic entities](../diagnostic-entities.md) every device gets.

## How a reading is read

The first read of each reading comes about a minute after the hub starts, then one every
`update_interval`. A read waits while the hub is busy with a command, while the device moves and while
another controller is using the device's data transport, and it closes the transfer at once when
another controller starts one. When the device does not answer, answers without a value, answers
an empty object or is busy, the sensor keeps its last value and the reading is read again at the next
interval. A measurement (the heat pump's outdoor temperature) shows no value after repeated misses
rather than an old one; a counter keeps its last value.
A device that answers the open with an error or with status 3, meaning it does not keep the object, is
not read again until the next boot, and the log names it once. A kind that has no status to read is sent no status read.

## See also

- [Configuration reference](index.md) — the shared keys and the companion diagnostic sensors
- [Diagnostic probes](../diagnostic-probes.md#reading-a-device-object) — reading a device's objects by hand
