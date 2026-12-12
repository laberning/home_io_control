# Exterior heating
<!-- doxygen-label: cfg_fan -->

A terrace or patio heater appears in Home Assistant as a fan: on or off, and a speed from 1 to
100 % that is the heat level.

> [!NOTE]
> **Status: untested.** No report from a real exterior heater exists. If you own one, please try it
> and [report what happens](../contributing.md#reporting-unsupported-devices): success, silence and
> a wrong level are all useful.

```yaml
fan:
  - platform: home_io_control
    name: "Terrace Heater"
    io_device_id: "6F7081"
    io_device_type: "exterior_heating"
```

Scan Paired Devices and Discover & Pair print a ready-to-paste `fan:` block for an exterior heater.

## Configuration variables:

- `io_device_type` (Optional): `exterior_heating`.
- `io_subtype` (Optional): `58` declares a heater that is on/off only, so its fan has no speed.
- All standard options from the ESPHome fan schema also apply.

The keys every entity shares, such as `name`, `io_device_id`, `io_device_type` and `low_power`, are in
[Options every entity shares](index.md#options-every-entity-shares).

## Supported device types

Exterior heating, node type 21 (`exterior_heating`): a heater with a heat level and no setpoint.
A heater with a setpoint or with heating levels is a `climate:` entity; see
[Heating and climate](climate.md).

## Entities this creates

One fan, and the [companion diagnostic entities](../diagnostic-entities.md) every device gets.

## How the entity behaves

- **Setting a speed** sends that heat level and turns the heater on.
- **Turning on without a speed** uses the last level the heater was at, else full heat.
- **Turning off** sends 0 % heat. The fan keeps its last level, so the next turn-on returns to it.
- **A subtype 58 heater** is on (full heat) or off.
- **The card shows the commanded state** until the heater's status reply replaces it. The hub reads
  the heater about five seconds after boot and a few seconds after every command.
- **A change made at the heater itself** shows after the next command or reboot.
- **Nothing is restored at boot.** The first status read decides what the fan shows.

## Full example

```yaml
fan:
  - platform: home_io_control
    name: "Terrace Heater"
    io_device_id: "6F7081"
    io_device_type: "exterior_heating"

  - platform: home_io_control
    name: "Patio Heater On Off"
    io_device_id: "708192"
    io_device_type: "exterior_heating"
    io_subtype: 58
```

## How the heat level is sent

Heat `p` % is sent as the IO position `100 - p`, the same mapping a dimmable light uses. The main
parameter is the position times `0x200`, so 100 % heat is `0x0000` and off is `0xC800` (VELUX KLF 200
API specification, Table 277). Every exterior heater is sent the main parameter only, without a
functional-parameter block, which is valid on any device.

## See also

- [Heating and climate](climate.md): electrical heaters with a setpoint or heating levels
- [Device types and manufacturers](../device-types.md#node-types-and-subtypes): the node-type table
