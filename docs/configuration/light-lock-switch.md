# Lights, locks and switches
<!-- doxygen-label: cfg_light_lock_switch -->

A light, a lock and an on/off switch each appear as the matching Home Assistant entity. Lights are
confirmed on a Somfy Izymo dimmer, switches are reported on a Somfy Izymo on/off receiver, and
locks are untested.

The keys every entity shares, such as `name`, `io_device_id`, `io_device_type` and `low_power`, are in
[Options every entity shares](index.md#options-every-entity-shares). Every
entity also gets the [companion diagnostic entities](../diagnostic-entities.md).

## Lights

A light is on/off by default; `dimmable: true` adds brightness. Light control is confirmed on a
[Somfy Izymo dimmer](../devices/somfy-izymo-dimmer.md), on/off and with brightness.

```yaml
light:
  - platform: home_io_control
    name: "Garden Light"
    io_device_id: "D15C05"
```

### Configuration variables:

- `io_device_type` (Optional): `light`, or a raw integer such as `0x06` from a pairing log.
- `dimmable` (Optional, default `false`): Adds brightness control. A light does not report whether
  it takes intermediate levels, so you opt in. Leave it unset for an on/off light. A light declared
  with `io_subtype: 58` is on/off only (VELUX KLF 200 API specification, Appendix 2), so the build
  rejects `dimmable: true` on it.
- All standard options from the ESPHome light schema also apply.

### How a light behaves

- **Brightness is applied at once**, without a fade. ESPHome's default 1 second transition would
  send a stream of commands that replace each other. Set `default_transition_length` if you want a
  fade anyway: a transition sends only its end value, as one command.
- **The light shows the device's level** again once a command has been sent.
- **A command to a device whose known type is not a light is refused**, and the log shows a
  `Rejecting light command` warning.

### Full example

```yaml
light:
  - platform: home_io_control
    id: garden_light
    name: "Garden Light"
    io_device_id: "D15C05"

  - platform: home_io_control
    id: dimmable_light
    name: "Dimmable Light"
    io_device_id: "D15C06"
    dimmable: true
```

A light that only listens for a remote is a one-way identity:
[A light for the identity](oneway-transmit.md#a-light-for-the-identity).

## Locks

> [!NOTE]
> **Status: untested.** No report from a real IO-Homecontrol lock exists. Treat its behaviour as
> unconfirmed and [report what you find](../contributing.md#reporting-unsupported-devices).

```yaml
lock:
  - platform: home_io_control
    id: front_door_lock
    name: "Front Door Lock"
    io_device_id: "D0A9C0"
    io_device_type: "lock"
    status_poll_interval: 2s
```

### Configuration variables:

- `io_device_type` (Optional): `lock`, or a raw integer such as `0x09` from a pairing log.
- All standard options from the ESPHome lock schema also apply.

### How a lock behaves

- **Lock and unlock** are the two commands. They are sent as the protocol's 0 and 100 positions.
- **ESPHome's `open` and code-protected locking are not offered**, because how a lock takes them is
  not confirmed.
- **A command to a device whose known type is not a lock is refused**, and the log shows a
  `Rejecting lock command` warning.

## Switches

A switch is on or off. One report covers it: a Somfy Izymo on/off receiver, which pairs as an
`on_off_switch` of subtype 2, switches on and off and follows a linked Somfy io remote
(issue #57).

```yaml
switch:
  - platform: home_io_control
    id: irrigation_switch
    name: "Irrigation Switch"
    io_device_id: "112233"
```

### Configuration variables:

- `io_device_type` (Optional): `on_off_switch`, or a raw integer such as `0x0F` from a pairing log.
- All standard options from the ESPHome switch schema also apply.

A command to a device whose known type is not a switch is refused, and the log shows a
`Rejecting switch command` warning.

## What a command carries

A command to a light, lock or switch carries the main parameter only, because these devices have
no speed to choose. They take no `travel_speed:` or `silent:` key.

When a device answers a command with a non-zero result code, such as one that says a parameter is
unknown, the hub logs a warning the first time the device answers with that code in a boot and a
DEBUG line each time after. Result code 10 says the device ran the command with a value it
adjusted, so it is logged at DEBUG only.

## See also

- [Diagnostic entities](../diagnostic-entities.md): what the companion sensors report
- [ESPHome Light Component](https://esphome.io/components/light/) ·
  [Lock](https://esphome.io/components/lock/) ·
  [Switch](https://esphome.io/components/switch/)
